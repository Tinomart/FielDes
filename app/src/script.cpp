/*
FielDes: field-driven design
Derived from Studio, a simple GUI for the libfive CAD kernel
Copyright (C) 2017  Matt Keeter

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
*/
#include <algorithm>
#include <cmath>

#include <QAbstractItemView>
#include <QCompleter>
#include <QContextMenuEvent>
#include <QInputDialog>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QStringListModel>
#include <QTextBlock>
#include <QToolTip>
#include <QApplication>
#include <QCryptographicHash>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>

#include "fieldes/i18n.hpp"
#include "fieldes/script.hpp"
#include "fieldes/formatter.hpp"
#include "fieldes/color.hpp"
#include "fieldes/theme.hpp"

namespace FielDes {

namespace {
bool isIdentChar(QChar c) { return c.isLetterOrNumber() || c == '_'; }

// Is column `col` of `line` inside a string literal or a comment?
// (Single-line approximation: good enough for completion / bracket work.)
bool inStringOrComment(const QString& line, int col)
{
    QChar quote = 0;
    for (int i=0; i < col && i < line.size(); ++i)
    {
        const QChar c = line[i];
        if (quote != QChar(0))
        {
            if (c == '\\') { ++i; continue; }
            if (c == quote) quote = 0;
        }
        else if (c == '"' || c == '\'') quote = c;
        else if (c == '#') return true;
    }
    return quote != QChar(0);
}

// "name = ..." at the start of a line (not name == ...): the name
QString assignedName(const QString& text)
{
    static const QRegularExpression re(R"(^([A-Za-z_]\w*)\s*=(?!=))");
    const auto m = re.match(text);
    return m.hasMatch() ? m.captured(1) : QString();
}

// "name = handles(name, ...", gizmo, lock ... : a statement that goes on with a model that is already defined: the name.  (FielDes writes them one
// argument to a line -- `name = handles(` and `name,` under it -- so the first argument may be on the next line)
QString setupOf(const QTextBlock& block)
{
    static const QRegularExpression head(R"(^([A-Za-z_]\w*)\s*=\s*(?:handles|place|lock|render_cache|custom_resolution)\(\s*([A-Za-z_]\w*)?)");
    static const QRegularExpression first(R"(^\s*([A-Za-z_]\w*)\s*[,)])");
    // (and `name` on a line of its own: the line that shows the model goes on with it too -- or `# hidden: name`, the line that says the model is not shown)
    static const QRegularExpression bare(R"(^(?:#\s*hidden:\s?)*([A-Za-z_]\w*)\s*(?:#.*)?$)");
    const auto shown = bare.match(block.text());
    if (shown.hasMatch()) return shown.captured(1);
    const auto m = head.match(block.text());
    if (!m.hasMatch()) return QString();
    QString argument = m.captured(2);
    if (argument.isEmpty() && block.next().isValid())
    {
        const auto n = first.match(block.next().text());
        if (n.hasMatch()) argument = n.captured(1);
    }
    return argument == m.captured(1) ? argument : QString();
}

// Net bracket depth change of a line (outside strings and comments)
int bracketDelta(const QString& line)
{
    int depth = 0;
    QChar quote = 0;
    for (int i=0; i < line.size(); ++i)
    {
        const QChar c = line[i];
        if (quote != QChar(0))
        {
            if (c == '\\') { ++i; continue; }
            if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') quote = c;
        else if (c == '#') break;
        else if (c == '(' || c == '[' || c == '{') depth++;
        else if (c == ')' || c == ']' || c == '}') depth--;
    }
    return depth;
}

// The last line of the statement that starts at `s`: the line its brackets close on (`s` itself when it closes them).  `closed` says whether they do
// close before the end of the text (a statement being typed has an open bracket, and goes on to the end)
int statementEnd(const QTextBlock& s, bool* closed = nullptr)
{
    int end = s.blockNumber();
    int depth = bracketDelta(s.text());
    for (QTextBlock n = s.next(); depth > 0 && n.isValid(); n = n.next())
    {
        depth += bracketDelta(n.text());
        end = n.blockNumber();
    }
    if (closed) *closed = depth <= 0;
    return end;
}

const QRegularExpression& sectionMarker()
{
    static const QRegularExpression r(R"(^\s*#\s*(%%|region\b|SECTION\b))");
    return r;
}
const QRegularExpression& regionStart()
{
    static const QRegularExpression r(R"(^\s*#\s*region\b)");
    return r;
}
const QRegularExpression& regionEnd()
{
    static const QRegularExpression r(R"(^\s*#\s*endregion\b)");
    return r;
}
}   // anonymous namespace

Script::Script(QWidget* parent)
    : QPlainTextEdit(parent)
{
    m_gutter = new ScriptGutter(this);
    connect(this, &QPlainTextEdit::blockCountChanged,
            this, [this](int){ updateGutterWidth(); });
    connect(this, &QPlainTextEdit::updateRequest,
            this, &Script::updateGutter);
    connect(this, &QPlainTextEdit::cursorPositionChanged,
            this, &Script::onCursorMoved);
    connect(document(), &QTextDocument::contentsChange, this, &Script::trackBreakpoints);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (!m_holes.isEmpty() && (textCursor().blockNumber() < m_holeFirst || textCursor().blockNumber() > m_holeLast)) m_holes.clear();
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (hasFocus() && m_programmatic == 0) emit(userCursorMoved(textCursor().blockNumber(), textCursor().positionInBlock()));
    });
    connect(document(), &QTextDocument::contentsChange,
            this, &Script::onContentsChange);
    // The shades of the objects follow the text a moment after it stops changing
    m_shadeTimer = new QTimer(this);
    m_shadeTimer->setSingleShot(true);
    m_shadeTimer->setInterval(150);
    connect(m_shadeTimer, &QTimer::timeout, this, &Script::updateBlockShading);
    connect(document(), &QTextDocument::contentsChanged, m_shadeTimer, QOverload<>::of(&QTimer::start));
    updateGutterWidth();

    m_completionModel = new QStringListModel(this);
    m_completer = new QCompleter(m_completionModel, this);
    m_completer->setWidget(this);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_completer->setModelSorting(QCompleter::CaseInsensitivelySortedModel);
    m_completer->setWrapAround(false);
    m_completer->setMaxVisibleItems(12);
    connect(m_completer, QOverload<const QString&>::of(&QCompleter::activated),
            this, &Script::insertCompletion);

    m_wordScanTimer.setSingleShot(true);
    m_wordScanTimer.setInterval(400);
    connect(document(), &QTextDocument::contentsChanged,
            &m_wordScanTimer, QOverload<>::of(&QTimer::start));
    connect(&m_wordScanTimer, &QTimer::timeout, this, &Script::rescanScriptWords);

    m_flashTimer.setSingleShot(true);
    m_flashTimer.setInterval(900);
    connect(&m_flashTimer, &QTimer::timeout,
            this, [this]{ setSelections(SEL_FLASH, {}); });

    viewport()->setMouseTracking(true);
    m_hoverTimer.setSingleShot(true);
    m_hoverTimer.setInterval(70);
    connect(&m_hoverTimer, &QTimer::timeout, this, [this] {
        // (the mouse rests on a name: its documentation, unless a button is down or a menu or the completion has the keyboard)
        if (QApplication::mouseButtons() != Qt::NoButton || m_completer->popup()->isVisible()) return;
        showDocAt(m_hoverPos, m_hoverGlobal);
    });
    onCursorMoved();
}

void Script::bind(Formatter* f) {
    m_formatter = f;
}

////////////////////////////////////////////////////////////////////////////////
// Extra-selection layers

void Script::setSelections(SelectionLayer layer,
                           const QList<QTextEdit::ExtraSelection>& sels)
{
    m_layers[layer] = sels;
    refreshSelections();
}

void Script::refreshSelections()
{
    QList<QTextEdit::ExtraSelection> all;
    for (int i=0; i < SEL_COUNT; ++i)
    {
        all.append(m_layers[i]);
    }
    setExtraSelections(all);
}

void Script::setErrorLine(int line)
{
    // (an error inside a folded section opens it: it is not to be hidden)
    if (line >= 0 && line != m_errorLine)
    {
        const QTextBlock b = document()->findBlockByNumber(line);
        if (b.isValid()) ensureBlockVisible(b);
    }
    m_errorLine = line;
    m_gutter->update();
}

////////////////////////////////////////////////////////////////////////////////
// Breakpoints

QList<int> Script::breakpoints() const
{
    QList<int> lines;
    for (const auto& b : m_breakpoints)
    {
        if (b.dormant) continue;
        const int line = b.cursor.blockNumber() + 1;
        if (!lines.contains(line))
        {
            lines << line;
        }
    }
    std::sort(lines.begin(), lines.end());
    return lines;
}

bool Script::hasBreakpoint(int block) const
{
    for (const auto& b : m_breakpoints)
    {
        if (!b.dormant && b.cursor.blockNumber() == block)
        {
            return true;
        }
    }
    return false;
}

Script::Breakpoint Script::makeBreakpoint(const QTextBlock& block) const
{
    Breakpoint b;
    b.cursor = QTextCursor(block);
    b.cursor.setKeepPositionOnInsert(true);
    b.text = block.text().trimmed();
    b.pos = block.position();
    b.length = block.length() - 1;
    return b;
}

// A breakpoint is about the code on its line.  A cursor at the start of the line follows the line through most edits, and three kinds
// of edit it gets wrong, which this puts right (it runs after the document has moved the cursors):
//  - text typed at the very start of the line that holds a line break (Enter, a pasted line): the cursor stays before it, on the
//    new blank line, while the code is below it: the breakpoint goes down to the line the code is on;
//  - the line is deleted: the cursor lands on the line below, and the breakpoint was on that other statement: it is put away
//    instead, to wait a while -- for an undo, which puts the same text back, or for the line pasted somewhere else (cut and paste
//    moves a line, with its breakpoint);
//  - a stretch of lines is replaced by the same lines in another order (moving a line up or down): all the cursors in it land
//    at the start: each goes to the line that says what it said.
// Editing the text of the line, even deleting all of it, leaves the breakpoint where it is: the line is still there.
void Script::trackBreakpoints(int position, int removed, int added)
{
    if (m_breakpoints.isEmpty()) return;
    QTextDocument* doc = document();
    const int last = std::max(0, doc->characterCount() - 1);
    auto blockAt = [&](int p) { return doc->findBlock(std::max(0, std::min(p, last))); };

    // The first line (from `from`, to the end of what was added) that says `text`, the one nearest `near` (0..1 through the stretch)
    auto find = [&](const QString& text, double near) -> QTextBlock {
        QTextBlock best;
        double bestGap = 2.0;
        for (QTextBlock blk = blockAt(position); blk.isValid() && blk.position() <= position + added; blk = blk.next())
        {
            if (blk.text().trimmed() != text) continue;
            const double at = added > 0 ? double(blk.position() - position) / added : 0.0;
            if (std::abs(at - near) < bestGap)
            {
                bestGap = std::abs(at - near);
                best = blk;
            }
        }
        return best;
    };

    bool changed = false;
    for (Breakpoint& b : m_breakpoints)
    {
        if (b.dormant)
        {
            ++b.age;
            continue;
        }
        const int p0 = b.pos, end0 = b.pos + b.length;
        if (removed == 0 && added > 0 && p0 == position)
        {
            // (the code is on the line the end of what was added is on)
            b.cursor.setPosition(blockAt(position + added).position());
        }
        else if (removed > 0 && p0 >= position && p0 < position + removed
                 && b.cursor.position() == position && b.cursor.block().text().trimmed() != b.text)
        {
            // The line was in what was removed, and the cursor, which the document has put at the start of what was removed, is not
            // on it.  (A cursor anywhere else, in a stretch that several edits made at once -- the model tree's -- was moved by each of
            // them as it should be: it is left alone)
            const bool textGone = position <= p0 && position + removed >= end0;
            const bool breakGone = position <= p0 - 1 || position + removed >= end0 + 1;
            if (textGone && breakGone)
            {
                if (added == 0)
                {
                    b.dormant = true;
                    b.age = 0;
                    changed = true;
                    continue;
                }
                if (!b.text.isEmpty())
                {
                    const QTextBlock to = find(b.text, removed > 0 ? double(p0 - position) / removed : 0.0);
                    if (to.isValid()) b.cursor.setPosition(to.position());
                }
            }
        }
    }

    // The ones put away come back when their line does: the same text on a line made by this change
    if (added > 0)
    {
        for (Breakpoint& b : m_breakpoints)
        {
            if (!b.dormant || b.age == 0 || b.text.isEmpty()) continue;
            const QTextBlock to = find(b.text, 0.0);
            if (!to.isValid()) continue;
            b.cursor.setPosition(to.position());
            b.dormant = false;
            changed = true;
        }
    }

    // Every cursor at the start of its line again, and the line as it is now
    for (int i = m_breakpoints.size() - 1; i >= 0; --i)
    {
        Breakpoint& b = m_breakpoints[i];
        if (b.dormant)
        {
            if (b.age > 8) m_breakpoints.removeAt(i);
            continue;
        }
        const QTextBlock blk = blockAt(b.cursor.position());
        b.cursor.setPosition(blk.position());
        b.text = blk.text().trimmed();
        b.pos = blk.position();
        b.length = blk.length() - 1;
    }
    if (changed)
    {
        m_gutter->update();
        emit breakpointsChanged();
    }
}

void Script::toggleBreakpoint(int block)
{
    if (block < 0 || block >= blockCount())
    {
        return;
    }
    if (hasBreakpoint(block))
    {
        for (int i = m_breakpoints.size() - 1; i >= 0; --i)
        {
            if (!m_breakpoints[i].dormant && m_breakpoints[i].cursor.blockNumber() == block)
            {
                m_breakpoints.removeAt(i);
            }
        }
    }
    else
    {
        m_breakpoints << makeBreakpoint(document()->findBlockByNumber(block));
    }
    m_gutter->update();
    emit breakpointsChanged();
}

void Script::clearBreakpoints()
{
    if (!m_breakpoints.isEmpty())
    {
        m_breakpoints.clear();
        m_gutter->update();
        emit breakpointsChanged();
    }
}

void Script::setBreakpoints(const QList<int>& lines)
{
    m_breakpoints.clear();
    for (const int line : lines)
    {
        if (line < 1 || line > blockCount()) continue;
        m_breakpoints << makeBreakpoint(document()->findBlockByNumber(line - 1));
    }
    m_gutter->update();
    emit breakpointsChanged();
}

void Script::setPausedLine(int line)
{
    m_pausedLine = line;
    QList<QTextEdit::ExtraSelection> sels;
    if (line >= 0)
    {
        const QTextBlock b = document()->findBlockByNumber(line);
        if (b.isValid())
        {
            QTextEdit::ExtraSelection s;
            s.cursor = QTextCursor(b);
            s.format.setBackground(QColor(Color::yellow.red(), Color::yellow.green(),
                                          Color::yellow.blue(), 70));
            s.format.setProperty(QTextFormat::FullWidthSelection, true);
            sels << s;
        }
    }
    setSelections(SEL_PAUSE, sels);
    // (The text cursor is not moved: every edit runs the script again, and a run that stops at a breakpoint used to put the cursor on
    // the stop after every key typed.  The view goes to the stop only when the script is not the widget in use)
    if (line >= 0 && !hasFocus())
    {
        revealLine(line);
    }
    m_gutter->update();
}

////////////////////////////////////////////////////////////////////////////////
// Gutter

// The gutter's own type: a size smaller than the script's
static QFont gutterFont(const QFont& scriptFont)
{
    QFont f = scriptFont;
    f.setPointSizeF(std::max(7.0, scriptFont.pointSizeF() * 0.8));
    return f;
}

// The column at the gutter's left edge where breakpoints are set
static int breakpointColumn(const QFontMetrics& fm)
{
    return fm.height() / 2 + 6;
}

// The column at the gutter's right edge where a block folds: wide enough for an arrow that can be seen and hit
static int foldColumn(const QFontMetrics& fm)
{
    return std::max(16, fm.height() * 5 / 4);
}

int Script::gutterWidth() const
{
    const QFontMetrics fm(gutterFont(document()->defaultFont()));
    const int digits = std::max(2, int(QString::number(std::max(1, blockCount())).length()));
    return breakpointColumn(fm) + 4 + fm.horizontalAdvance(QLatin1Char('9')) * digits + foldColumn(fm);
}

void Script::updateGutterWidth()
{
    setViewportMargins(gutterWidth(), 0, 0, 0);
}

void Script::updateGutter(const QRect& rect, int dy)
{
    if (dy)
    {
        m_gutter->scroll(0, dy);
    }
    else
    {
        m_gutter->update(0, rect.y(), m_gutter->width(), rect.height());
    }
    if (rect.contains(viewport()->rect()))
    {
        updateGutterWidth();
    }
}

void Script::resizeEvent(QResizeEvent* e)
{
    QPlainTextEdit::resizeEvent(e);
    const QRect cr = contentsRect();
    m_gutter->setGeometry(QRect(cr.left(), cr.top(), gutterWidth(), cr.height()));
}

void Script::paintGutter(QPaintEvent* event)
{
    QPainter p(m_gutter);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(event->rect(), Theme::gutter);
    p.setPen(Theme::border);
    p.drawLine(m_gutter->width() - 1, event->rect().top(), m_gutter->width() - 1, event->rect().bottom());

    const QFont scriptFont = document()->defaultFont();
    const QFont font = gutterFont(scriptFont);
    p.setFont(font);
    const QFontMetrics fm(font);
    const QFontMetrics sfm(scriptFont);
    const int markerSize = foldColumn(fm);
    const int numberRight = m_gutter->width() - markerSize - 4;
    const int current = textCursor().blockNumber();

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());

    while (block.isValid() && top <= event->rect().bottom())
    {
        if (block.isVisible() && bottom >= event->rect().top())
        {
            {   // the left column: a breakpoint (a red disc), an error (a dot),
                // the line a run is stopped before (an arrow)
                const int col = breakpointColumn(fm);
                const QPoint c(col / 2, top + sfm.height() / 2);
                const int r = std::max(3, fm.height() * 3 / 10);
                p.setPen(Qt::NoPen);
                if (hasBreakpoint(blockNumber))
                {
                    p.setBrush(Color::red);
                    p.drawEllipse(c, r, r);
                }
                if (blockNumber == m_errorLine)
                {
                    p.setBrush(hasBreakpoint(blockNumber) ? Color::base3 : Color::red);
                    p.drawEllipse(c, std::max(2, r / 2), std::max(2, r / 2));
                }
                if (blockNumber == m_pausedLine)
                {
                    QPainterPath arrow;
                    arrow.moveTo(c.x() - r, c.y() - r);
                    arrow.lineTo(c.x() + r, c.y());
                    arrow.lineTo(c.x() - r, c.y() + r);
                    arrow.closeSubpath();
                    p.setPen(QPen(Color::base03, 1));
                    p.setBrush(Color::yellow);
                    p.drawPath(arrow);
                }
            }
            p.setPen(blockNumber == current ? (Theme::dark() ? Theme::text : Color::base00) : Color::base1);
            p.drawText(0, top, numberRight, sfm.height(), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(blockNumber + 1));

            int end;
            if (foldRange(blockNumber, &end))
            {
                const bool folded = isFolded(blockNumber);
                const double cx = numberRight + 4 + markerSize / 2.0;
                const double cy = top + sfm.height() / 2.0;
                const double s = markerSize * 0.30;
                QPainterPath tri;
                if (folded)
                {   // pointing right
                    tri.moveTo(cx - s * 0.6, cy - s);
                    tri.lineTo(cx + s * 0.9, cy);
                    tri.lineTo(cx - s * 0.6, cy + s);
                }
                else
                {   // pointing down
                    tri.moveTo(cx - s, cy - s * 0.6);
                    tri.lineTo(cx + s, cy - s * 0.6);
                    tri.lineTo(cx, cy + s * 0.9);
                }
                tri.closeSubpath();
                p.setPen(Qt::NoPen);
                p.setBrush(folded ? Color::blue : Color::base0);
                p.drawPath(tri);
            }
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
        ++blockNumber;
    }
}

void Script::gutterPressed(QMouseEvent* event)
{
    QTextBlock block = firstVisibleBlock();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    while (block.isValid())
    {
        const int h = qRound(blockBoundingRect(block).height());
        if (block.isVisible() && event->pos().y() >= top && event->pos().y() < top + h)
        {
            const QFontMetrics fm(gutterFont(document()->defaultFont()));
            const int markerSize = foldColumn(fm);
            int end;
            if (event->pos().x() < breakpointColumn(fm))
            {
                toggleBreakpoint(block.blockNumber());
            }
            else if (event->pos().x() >= m_gutter->width() - markerSize - 6 &&
                foldRange(block.blockNumber(), &end))
            {
                setFolded(block.blockNumber(), !isFolded(block.blockNumber()));
            }
            else
            {   // Click on a line number selects the line
                QTextCursor c(block);
                c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
                setTextCursor(c);
            }
            return;
        }
        top += h;
        block = block.next();
    }
}

////////////////////////////////////////////////////////////////////////////////
// Folding

int Script::indentOf(const QTextBlock& b) const
{
    const QString t = b.text();
    int col = 0;
    for (QChar c : t)
    {
        if (c == ' ') col++;
        else if (c == '\t') col += 4;
        else break;
    }
    return col;
}

bool Script::isBlankOrComment(const QTextBlock& b) const
{
    const QString t = b.text().trimmed();
    return t.isEmpty() || t.startsWith('#');
}

int Script::objectEnd(const QTextBlock& b) const
{
    // An object is a top-level `name = <call>(...)` and the statements that go on with the same name (`name = handles(...)`, `name = lock(name)`, `name`, ...), to the end of their brackets
    if (!b.isValid() || indentOf(b) != 0) return -1;
    const QString text = b.text();
    const QString name = assignedName(text);
    if (name.isEmpty() || !setupOf(b).isEmpty()) return -1;
    // (what is made by a call: `x = 5` or `x = a + b` is a number, not an object; the functions of Python and of the script's own numbers make none either)
    static const QRegularExpression call(R"(=\s*(?:[A-Za-z_]\w*\.)*([A-Za-z_]\w*)\s*\()");
    const auto m = call.match(text);
    if (!m.hasMatch()) return -1;
    static const QSet<QString> numbers = {"var", "int", "float", "str", "len", "range", "list", "dict", "tuple", "set", "sum", "min", "max", "abs", "round", "sorted",
                                          "enumerate", "zip", "bool", "open", "input", "roi", "roi_resolution", "progress", "print", "evaluate", "field_range",
                                          "volume_of", "mass_properties", "find_extent", "sample_grid", "result_summary"};
    if (numbers.contains(m.captured(1))) return -1;
    int last = statementEnd(b);
    QTextBlock n = document()->findBlockByNumber(last).next();
    while (n.isValid() && setupOf(n) == name)
    {
        last = statementEnd(n);
        n = document()->findBlockByNumber(last).next();
    }
    return last;
}

void Script::updateBlockShading()
{
    QList<QTextEdit::ExtraSelection> sels;
    // Every second object has a background a shade away from the paper: a little lighter in the dark set, a little darker in the light one
    const QColor shade = Theme::mix(Theme::paper, Theme::text, Theme::dark() ? 0.07 : 0.045);
    int index = 0;
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
    {
        const int end = objectEnd(b);
        if (end < 0) continue;
        if (index++ % 2 == 1)
        {
            for (QTextBlock line = b; line.isValid() && line.blockNumber() <= end; line = line.next())
            {
                QTextEdit::ExtraSelection s;
                s.format.setBackground(shade);
                s.format.setProperty(QTextFormat::FullWidthSelection, true);
                s.cursor = QTextCursor(line);
                s.cursor.clearSelection();
                sels << s;
            }
        }
        b = document()->findBlockByNumber(end);
    }
    setSelections(SEL_BLOCKS, sels);
}

bool Script::foldRange(int blockNum, int* endOut) const
{
    QTextBlock b = document()->findBlockByNumber(blockNum);
    if (!b.isValid())
    {
        return false;
    }
    const QString text = b.text();
    const QString t = text.trimmed();
    if (t.isEmpty())
    {
        return false;
    }

    int end = -1;
    if (sectionMarker().match(text).hasMatch())
    {
        // "# %%" / "#SECTION" sections run to the next marker, "# region" ones to the matching
        // "# endregion" (inclusive), or the end of the file
        const bool region = regionStart().match(text).hasMatch();
        QTextBlock n = b.next();
        while (n.isValid())
        {
            if (region && regionEnd().match(n.text()).hasMatch())
            {
                end = n.blockNumber();
                break;
            }
            if (!region && sectionMarker().match(n.text()).hasMatch())
            {
                break;
            }
            if (!n.text().trimmed().isEmpty())
            {
                end = n.blockNumber();
            }
            n = n.next();
        }
    }
    else if (t.startsWith('#'))
    {
        // A run of three or more comment lines folds from its first line
        QTextBlock prev = b.previous();
        if (prev.isValid() && prev.text().trimmed().startsWith('#') &&
            !sectionMarker().match(prev.text()).hasMatch())
        {
            return false;
        }
        int count = 1;
        QTextBlock n = b.next();
        while (n.isValid() && n.text().trimmed().startsWith('#') &&
               !sectionMarker().match(n.text()).hasMatch())
        {
            end = n.blockNumber();
            count++;
            n = n.next();
        }
        if (count < 3)
        {
            end = -1;
        }
    }
    else
    {
        const int ind = indentOf(b);
        // An assignment whose brackets span several lines (`x = sphere(` ... `)`) is a statement to its closing bracket -- the line of the bracket
        // included, which the indentation does not reach when it stands at the left margin
        bool closed = true;
        if (ind == 0 && !assignedName(text).isEmpty() && bracketDelta(text) > 0)
        {
            end = statementEnd(b, &closed);
            if (!closed) end = -1;
        }
        // Otherwise an indented block: the following non-blank lines indented deeper
        else
        {
            QTextBlock n = b.next();
            while (n.isValid())
            {
                if (!n.text().trimmed().isEmpty())
                {
                    if (indentOf(n) <= ind)
                    {
                        break;
                    }
                    end = n.blockNumber();
                }
                n = n.next();
            }
            // Otherwise, a statement whose brackets span several lines
            if (end < 0)
            {
                end = statementEnd(b, &closed);
                if (!closed || end == blockNum) end = -1;
            }
        }

        // A model and its setup are one block: the definition of a variable folds together with the statements that go on with it
        // (`x = handles(x, ...)`, `x = lock(x)` ...), and those have no arrow of their own
        if (indentOf(b) == 0)
        {
            const QString setupName = setupOf(b);
            if (!setupName.isEmpty())
            {
                // (part of the block above when the statement before it is the definition, or another setup, of the same variable)
                QTextBlock p = b.previous();
                int looked = 0;
                while (p.isValid() && looked++ < 5000)
                {
                    const QString pt = p.text();
                    const QString trimmed = pt.trimmed();
                    const bool continuation = trimmed.isEmpty() || indentOf(p) > 0 || trimmed[0] == ')' || trimmed[0] == ']' || trimmed[0] == '}';
                    if (!continuation) break;
                    if (trimmed.isEmpty()) return false;        // (a blank line ends the block)
                    p = p.previous();
                }
                if (p.isValid() && (assignedName(p.text()) == setupName || setupOf(p) == setupName)) return false;
            }
            const QString name = assignedName(text);
            if (!name.isEmpty() && setupName.isEmpty() && setupOf(b).isEmpty())
            {
                int last = end > blockNum ? end : blockNum;
                QTextBlock n = document()->findBlockByNumber(last).next();
                while (n.isValid() && setupOf(n) == name)
                {
                    last = statementEnd(n);
                    n = document()->findBlockByNumber(last).next();
                }
                if (last > end)
                {
                    const auto picksFromImport = [&]() {
                        static const QRegularExpression pick(R"(^[A-Za-z_]\w*\s*=\s*([A-Za-z_]\w*)\s*(\[[^\]]*\]\s*)+(#.*)?$)");
                        static const QRegularExpression importCall(R"(\bimport_\w+\s*\()");
                        const auto m = pick.match(t);
                        if (!m.hasMatch()) return false;
                        for (QTextBlock p = b.previous(); p.isValid(); p = p.previous())
                        {
                            if (assignedName(p.text()) == m.captured(1)) return importCall.match(p.text()).hasMatch();
                        }
                        return false;
                    };
                    bool onlyNotes = end < 0 && picksFromImport();
                    for (QTextBlock s = b.next(); onlyNotes && s.isValid() && s.blockNumber() <= last; s = s.next())
                    {
                        const QString line = s.text().trimmed();
                        onlyNotes = line.isEmpty() || line.startsWith('#');
                    }
                    if (!onlyNotes) end = last;
                }
            }
        }
    }

    if (end > blockNum)
    {
        if (endOut) *endOut = end;
        return true;
    }
    return false;
}

bool Script::isFolded(int blockNum) const
{
    QTextBlock b = document()->findBlockByNumber(blockNum);
    return b.isValid() && b.isVisible() && b.next().isValid() && !b.next().isVisible() && !internalBlocks().contains(b.next().blockNumber());
}

void Script::setFolded(int blockNum, bool folded)
{
    int end;
    if (!foldRange(blockNum, &end))
    {
        return;
    }
    QTextBlock header = document()->findBlockByNumber(blockNum);
    QTextBlock last = document()->findBlockByNumber(end);

    // Don't leave the text cursor inside a hidden region
    if (folded)
    {
        const int pos = textCursor().position();
        if (pos > header.position() + header.length() - 1 &&
            pos <= last.position() + last.length() - 1)
        {
            QTextCursor c(header);
            c.movePosition(QTextCursor::EndOfBlock);
            setTextCursor(c);
        }
    }

    const bool was = isFolded(blockNum);
    const QSet<int>& internal = internalBlocks();
    for (QTextBlock b = header.next(); b.isValid() && b.blockNumber() <= end; b = b.next())
    {
        if (!folded && internal.contains(b.blockNumber())) continue;          // (what the program keeps for itself stays hidden)
        b.setVisible(!folded);
    }
    document()->markContentsDirty(header.position(),
                                  last.position() + last.length() - header.position());
    viewport()->update();
    m_gutter->update();
    ensureCursorVisible();
    if (was != folded) emit(foldToggled(blockNum, folded));
}

void Script::toggleFoldAtCursor()
{
    // Fold the innermost region containing the cursor
    int n = textCursor().blockNumber();
    for (int b = n; b >= 0; --b)
    {
        int end;
        if (foldRange(b, &end) && end >= n)
        {
            setFolded(b, !isFolded(b));
            return;
        }
    }
}

void Script::foldAll()
{
    // Fold top-level regions only (outermost first, so nested headers
    // inside them simply become hidden)
    for (QTextBlock b = document()->begin(); b.isValid(); )
    {
        int end;
        if (b.isVisible() && foldRange(b.blockNumber(), &end))
        {
            setFolded(b.blockNumber(), true);
            b = document()->findBlockByNumber(end).next();
        }
        else
        {
            b = b.next();
        }
    }
}

void Script::unfoldAll()
{
    bool changed = false;
    QList<int> opened;              // (the headers that were folded: the tree is told)
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
    {
        if (b.isVisible() && isFolded(b.blockNumber())) opened << b.blockNumber();
    }
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
    {
        if (!b.isVisible() && !internalBlocks().contains(b.blockNumber()))
        {
            b.setVisible(true);
            changed = true;
        }
    }
    if (changed)
    {
        document()->markContentsDirty(0, document()->characterCount());
        viewport()->update();
        m_gutter->update();
    }
    for (const int line : opened) emit(foldToggled(line, false));
}

const QSet<int>& Script::internalBlocks() const
{
    if (m_internalValid) return m_internal;
    static const QRegularExpression begin(R"(^\s*#\s*fieldes-internal:\s*begin\b)");
    static const QRegularExpression end(R"(^\s*#\s*fieldes-internal:\s*end\b)");
    m_internal.clear();
    QSet<int> run;
    bool inside = false;
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
    {
        const QString t = b.text();
        if (!inside && begin.match(t).hasMatch()) inside = true;
        if (inside) run << b.blockNumber();
        if (inside && end.match(t).hasMatch())
        {
            m_internal.unite(run);
            run.clear();
            inside = false;
        }
    }
    m_internalValid = true;
    return m_internal;
}

void Script::hideInternalRegion()
{
    const QSet<int>& hidden = internalBlocks();
    if (hidden.isEmpty()) return;
    bool changed = false;
    int first = -1;
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
    {
        if (!hidden.contains(b.blockNumber())) continue;
        if (first < 0) first = b.blockNumber();
        if (b.isVisible())
        {
            b.setVisible(false);
            changed = true;
        }
    }
    if (!changed) return;
    // (the text cursor is not left inside what is hidden)
    if (hidden.contains(textCursor().block().blockNumber()))
    {
        QTextBlock out = document()->findBlockByNumber(qMax(0, first - 1));
        while (out.isValid() && hidden.contains(out.blockNumber())) out = out.next();
        if (out.isValid())
        {
            QTextCursor c(out);
            c.movePosition(QTextCursor::EndOfBlock);
            setTextCursor(c);
        }
    }
    document()->markContentsDirty(0, document()->characterCount());
    viewport()->update();
    m_gutter->update();
}

void Script::validateFolds()
{
    // Any hidden run must be exactly the body of the visible fold header
    // right before it; anything else (e.g. a programmatic edit that
    // inserted lines into a folded region) is unhidden.  (The model tree is not told: an edit is no choice of the user's about the row -- a model
    // made from a menu gets its `handles(...)` line written under its call, into the lines that were just folded -- and the next tree sets the
    // folds to its rows again, the new line folded with the others)
    hideInternalRegion();
    const QSet<int>& internal = internalBlocks();
    bool changed = false;
    QTextBlock b = document()->begin();
    while (b.isValid())
    {
        if (b.isVisible() || internal.contains(b.blockNumber()))
        {
            b = b.next();
            continue;
        }
        QTextBlock first = b;
        QTextBlock last = b;
        while (b.isValid() && !b.isVisible() && !internal.contains(b.blockNumber()))
        {
            last = b;
            b = b.next();
        }
        int end;
        QTextBlock header = first.previous();
        if (!header.isValid() || !foldRange(header.blockNumber(), &end) ||
            end != last.blockNumber())
        {
            for (QTextBlock u = first; u.isValid() && u.blockNumber() <= last.blockNumber();
                 u = u.next())
            {
                u.setVisible(true);
            }
            changed = true;
        }
    }
    if (changed)
    {
        document()->markContentsDirty(0, document()->characterCount());
        viewport()->update();
        m_gutter->update();
    }
}

void Script::ensureBlockVisible(const QTextBlock& target)
{
    if (target.isValid() && internalBlocks().contains(target.blockNumber())) return;       // (never opened: it is not for the user)
    for (int guard=0; guard < 64 && target.isValid() && !target.isVisible(); ++guard)
    {
        QTextBlock h = target;
        while (h.isValid() && !h.isVisible())
        {
            h = h.previous();
        }
        if (!h.isValid())
        {
            break;
        }
        setFolded(h.blockNumber(), false);
    }
}

void Script::onContentsChange(int, int, int)
{
    m_linkCache.clear();
    m_internalValid = false;
    // Deferred: the layout must settle before re-checking fold shapes
    QTimer::singleShot(0, this, &Script::validateFolds);
}

////////////////////////////////////////////////////////////////////////////////
// Painting: folded-region ellipses and extra cursors

void Script::paintEvent(QPaintEvent* e)
{
    QPlainTextEdit::paintEvent(e);

    QPainter p(viewport());
    const QFontMetrics fm(document()->defaultFont());
    QTextBlock block = firstVisibleBlock();
    while (block.isValid())
    {
        const QRectF r = blockBoundingGeometry(block).translated(contentOffset());
        if (r.top() > viewport()->height())
        {
            break;
        }
        if (block.isVisible() && isFolded(block.blockNumber()))
        {
            int end = block.blockNumber();
            foldRange(block.blockNumber(), &end);
            const int hidden = std::max(0, end - block.blockNumber());
            const QString label = hidden > 1 ? T("... %1 lines").arg(hidden) : QString("...");
            const int x = int(r.left()) + fm.horizontalAdvance(block.text()) +
                          document()->documentMargin() + 6;
            QRect box(x, int(r.top()) + 2, fm.horizontalAdvance(" " + label + " "), fm.height() - 4);
            p.setPen(Theme::dark() ? Theme::border : Color::base1);
            p.setBrush(Theme::dark() ? Theme::gutter : Color::base2);
            p.drawRoundedRect(box, 3, 3);
            p.setPen(Theme::dark() ? Theme::muted : Color::base00);
            p.drawText(box, Qt::AlignCenter, label);
        }
        block = block.next();
    }

    for (const auto& c : m_extraCursors)
    {
        const QRect r = cursorRect(c);
        p.fillRect(QRect(r.left(), r.top(), 2, r.height()), Theme::dark() ? Theme::text : Color::base00);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Cursor tracking: current line and brackets

void Script::onCursorMoved()
{
    QTextEdit::ExtraSelection line;
    line.format.setBackground(Theme::dark() ? QColor(255, 255, 255, 14) : QColor(0, 0, 0, 12));
    line.format.setProperty(QTextFormat::FullWidthSelection, true);
    line.cursor = textCursor();
    line.cursor.clearSelection();
    m_layers[SEL_CURRENT_LINE] = {line};

    highlightBrackets();
    refreshSelections();
    m_gutter->update();

    ensureBlockVisible(textCursor().block());
}

void Script::highlightBrackets()
{
    m_layers[SEL_BRACKET].clear();

    const QTextCursor cur = textCursor();
    const QString text = document()->toPlainText();
    const int pos = cur.position();

    static const QString opens = "([{";
    static const QString closes = ")]}";

    auto matchFrom = [&](int i) -> int {
        const QChar c = text[i];
        int k = opens.indexOf(c);
        if (k >= 0)
        {
            int depth = 0;
            for (int j=i; j < text.size(); ++j)
            {
                if (text[j] == c) depth++;
                else if (text[j] == closes[k] && --depth == 0) return j;
            }
            return -1;
        }
        k = closes.indexOf(c);
        if (k >= 0)
        {
            int depth = 0;
            for (int j=i; j >= 0; --j)
            {
                if (text[j] == c) depth++;
                else if (text[j] == opens[k] && --depth == 0) return j;
            }
        }
        return -1;
    };

    int at = -1;
    if (pos < text.size() && (opens + closes).contains(text[pos]))
    {
        at = pos;
    }
    else if (pos > 0 && (opens + closes).contains(text[pos - 1]))
    {
        at = pos - 1;
    }
    if (at < 0)
    {
        return;
    }

    const int other = matchFrom(at);
    QTextCharFormat fmt;
    if (other >= 0)
    {
        fmt.setBackground(QColor(Color::blue.red(), Color::blue.green(), Color::blue.blue(), 60));
    }
    else
    {
        fmt.setBackground(QColor(Color::red.red(), Color::red.green(), Color::red.blue(), 60));
    }
    for (int i : {at, other})
    {
        if (i < 0) continue;
        QTextEdit::ExtraSelection s;
        s.format = fmt;
        s.cursor = QTextCursor(document());
        s.cursor.setPosition(i);
        s.cursor.setPosition(i + 1, QTextCursor::KeepAnchor);
        m_layers[SEL_BRACKET].append(s);
    }
}

////////////////////////////////////////////////////////////////////////////////
// Navigation helpers

namespace {
// While the program itself moves the text cursor (the tree took a row to its line, a value is selected), it is not the user who moved it: userCursorMoved is not sent
struct QuietCursor
{
    int& n;
    explicit QuietCursor(int& count) : n(count) { ++n; }
    ~QuietCursor() { --n; }
};
}   // namespace

void Script::goToLine(int line, bool flash)
{
    QuietCursor quiet(m_programmatic);
    QTextBlock b = document()->findBlockByNumber(std::max(0, line));
    if (!b.isValid())
    {
        return;
    }
    ensureBlockVisible(b);
    QTextCursor c(b);
    setTextCursor(c);

    // Centre the line in the view
    centerCursor();

    if (flash)
    {
        QTextEdit::ExtraSelection s;
        s.format.setBackground(QColor(Color::yellow.red(), Color::yellow.green(),
                                      Color::yellow.blue(), 90));
        s.format.setProperty(QTextFormat::FullWidthSelection, true);
        s.cursor = c;
        setSelections(SEL_FLASH, {s});
        m_flashTimer.start();
    }
}

void Script::scrollToLine(int line)
{
    QuietCursor quiet(m_programmatic);
    QTextBlock b = document()->findBlockByNumber(std::max(0, line));
    if (!b.isValid()) return;
    ensureBlockVisible(b);                  // (opens a fold that hides it)
    const QTextCursor keep = textCursor();
    setTextCursor(QTextCursor(b));
    centerCursor();
    setTextCursor(keep);
}

void Script::revealLine(int line)
{
    const QTextBlock b = document()->findBlockByNumber(std::max(0, line));
    if (!b.isValid()) return;
    ensureBlockVisible(b);                  // (opens a fold that hides it)
    // The scroll bar counts lines: moved by the distance the line is from the middle, measured, until it is there
    const int lineHeight = std::max(1, fontMetrics().lineSpacing());
    const int height = viewport()->height();
    QRectF r = blockBoundingGeometry(b).translated(contentOffset());
    if (r.top() >= 0 && r.bottom() <= height) return;
    for (int i = 0; i < 6; ++i)
    {
        r = blockBoundingGeometry(b).translated(contentOffset());
        const int delta = qRound((r.top() - (height - lineHeight) / 2.0) / lineHeight);
        if (delta == 0) break;
        verticalScrollBar()->setValue(verticalScrollBar()->value() + delta);
    }
}

void Script::selectRange(int line0, int col0, int line1, int col1)
{
    QuietCursor quiet(m_programmatic);
    QTextBlock b0 = document()->findBlockByNumber(line0);
    QTextBlock b1 = document()->findBlockByNumber(line1);
    if (!b0.isValid() || !b1.isValid())
    {
        return;
    }
    ensureBlockVisible(b0);
    ensureBlockVisible(b1);
    QTextCursor c(document());
    c.setPosition(b0.position() + std::min(col0, b0.length() - 1));
    c.setPosition(b1.position() + std::min(col1, b1.length() - 1), QTextCursor::KeepAnchor);
    setTextCursor(c);
    centerCursor();
}

void Script::promptGoToLine()
{
    bool ok = false;
    const int line = QInputDialog::getInt(
            this, T("Go to line"), T("Line (1 - %1):").arg(blockCount()),
            textCursor().blockNumber() + 1, 1, blockCount(), 1, &ok);
    if (ok)
    {
        goToLine(line - 1);
        setFocus();
    }
}

////////////////////////////////////////////////////////////////////////////////
// Line-editing commands

void Script::toggleComment()
{
    QTextCursor c = textCursor();
    QTextBlock first = document()->findBlock(c.selectionStart());
    QTextBlock last = document()->findBlock(c.selectionEnd());
    if (c.hasSelection() && last.position() == c.selectionEnd() && last != first)
    {
        last = last.previous();   // selection ending at column 0
    }

    // Comment out unless every non-blank line is already commented
    bool allCommented = true;
    int minIndent = INT_MAX;
    for (QTextBlock b = first; b.isValid(); b = b.next())
    {
        const QString t = b.text();
        if (!t.trimmed().isEmpty())
        {
            allCommented &= t.trimmed().startsWith('#');
            minIndent = std::min(minIndent, indentOf(b));
        }
        if (b == last) break;
    }
    if (minIndent == INT_MAX) minIndent = 0;

    QTextCursor e(document());
    e.beginEditBlock();
    for (QTextBlock b = first; b.isValid(); b = b.next())
    {
        const QString t = b.text();
        if (!t.trimmed().isEmpty())
        {
            if (allCommented)
            {
                const int i = t.indexOf('#');
                const int n = (i + 1 < t.size() && t[i + 1] == ' ') ? 2 : 1;
                e.setPosition(b.position() + i);
                e.setPosition(b.position() + i + n, QTextCursor::KeepAnchor);
                e.removeSelectedText();
            }
            else
            {
                e.setPosition(b.position() + minIndent);
                e.insertText("# ");
            }
        }
        if (b == last) break;
    }
    e.endEditBlock();
}

void Script::duplicateLines()
{
    QTextCursor c = textCursor();
    QTextBlock first = document()->findBlock(c.selectionStart());
    QTextBlock last = document()->findBlock(c.selectionEnd());

    const int start = first.position();
    const int end = last.position() + last.length() - 1;
    QTextCursor sel(document());
    sel.setPosition(start);
    sel.setPosition(end, QTextCursor::KeepAnchor);
    const QString text = sel.selectedText().replace(QChar::ParagraphSeparator, '\n');

    QTextCursor e(document());
    e.beginEditBlock();
    e.setPosition(end);
    e.insertText("\n" + text);
    e.endEditBlock();

    // Put the cursor on the copy, same relative position
    const int shift = text.length() + 1;
    QTextCursor n(document());
    n.setPosition(c.anchor() + shift);
    n.setPosition(c.position() + shift, QTextCursor::KeepAnchor);
    setTextCursor(n);
}

void Script::deleteLines()
{
    QTextCursor c = textCursor();
    QTextBlock first = document()->findBlock(c.selectionStart());
    QTextBlock last = document()->findBlock(c.selectionEnd());
    QTextCursor e(document());
    e.beginEditBlock();
    int start = first.position();
    int end = last.position() + last.length();   // includes the newline
    if (end > document()->characterCount() - 1)
    {
        end = document()->characterCount() - 1;
        start = std::max(0, start - 1);          // eat the previous newline
    }
    e.setPosition(start);
    e.setPosition(end, QTextCursor::KeepAnchor);
    e.removeSelectedText();
    e.endEditBlock();
}

void Script::moveLines(int dir)
{
    QTextCursor c = textCursor();
    QTextBlock first = document()->findBlock(c.selectionStart());
    QTextBlock last = document()->findBlock(c.selectionEnd());
    if (c.hasSelection() && last != first && last.position() == c.selectionEnd())
    {
        last = last.previous();
    }
    QTextBlock other = (dir < 0) ? first.previous() : last.next();
    if (!other.isValid())
    {
        return;
    }

    QTextCursor sel(document());
    sel.setPosition(first.position());
    sel.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
    const QString moving = sel.selectedText().replace(QChar::ParagraphSeparator, '\n');
    const QString otherText = other.text();

    const int anchorOff = c.anchor() - first.position();
    const int posOff = c.position() - first.position();

    QTextCursor e(document());
    e.beginEditBlock();
    if (dir < 0)
    {
        e.setPosition(other.position());
        e.setPosition(last.position() + last.length() - 1, QTextCursor::KeepAnchor);
        e.insertText(moving + "\n" + otherText);
    }
    else
    {
        e.setPosition(first.position());
        e.setPosition(other.position() + other.length() - 1, QTextCursor::KeepAnchor);
        e.insertText(otherText + "\n" + moving);
    }
    e.endEditBlock();

    const int newFirst = (dir < 0) ? other.position()
                                   : first.position() + otherText.length() + 1;
    QTextCursor n(document());
    n.setPosition(newFirst + anchorOff);
    n.setPosition(newFirst + posOff, QTextCursor::KeepAnchor);
    setTextCursor(n);
}

void Script::setFontSize(int size)
{
    QFont f = document()->defaultFont();
    f.setPointSize(size);
    document()->setDefaultFont(f);
    setTabStopDistance(QFontMetrics(f).horizontalAdvance("  "));
    updateGutterWidth();
    m_gutter->update();
}

void Script::zoomFont(int delta)
{
    const int size = std::max(6, std::min(40, document()->defaultFont().pointSize() + delta));
    setFontSize(size);
    QSettings().setValue("editor-font-size", size);
    emit(fontSizeChanged(size));
}

////////////////////////////////////////////////////////////////////////////////
// Completion

void Script::setCompletionWords(const QStringList& words)
{
    m_baseWords = words;
    m_baseWords.removeDuplicates();
}

void Script::setMemberWords(const QString& owner, const QStringList& words)
{
    m_memberWords[owner] = words;
}

void Script::setCallTips(const QMap<QString, QString>& tips)
{
    m_callTips = tips;
}

void Script::setLibraryDefinitions(const QMap<QString, QString>& defs)
{
    m_libraryDefs = defs;
}

void Script::copyVocabularyFrom(const Script& other)
{
    m_baseWords = other.m_baseWords;
    m_memberWords = other.m_memberWords;
    m_callTips = other.m_callTips;
    m_libraryDefs = other.m_libraryDefs;
    m_support = other.m_support;
}

void Script::rescanScriptWords()
{
    static const QRegularExpression ident(R"(\b[A-Za-z_][A-Za-z0-9_]{2,}\b)");
    QSet<QString> words;
    auto it = ident.globalMatch(document()->toPlainText());
    while (it.hasNext())
    {
        words.insert(it.next().captured(0));
    }
    m_scriptWords = QStringList(words.begin(), words.end());
}

QString Script::textUnderCursorForCompletion(QString* owner) const
{
    const QTextCursor c = textCursor();
    const QString line = c.block().text();
    const int col = c.positionInBlock();
    int start = col;
    while (start > 0 && isIdentChar(line[start - 1]))
    {
        --start;
    }
    if (owner)
    {
        owner->clear();
        if (start > 0 && line[start - 1] == '.')
        {
            int oe = start - 1, os = oe;
            while (os > 0 && isIdentChar(line[os - 1]))
            {
                --os;
            }
            *owner = line.mid(os, oe - os);
            if (owner->isEmpty())
            {
                *owner = "*";
            }
        }
    }
    return line.mid(start, col - start);
}

// How many arguments a call cannot do without, from the signature at the head of its documentation ("offset(shape, distance=1.0)": one):
// those with no default, not counting self, *args, **kwargs and the keyword-only ones
static int requiredArguments(const QString& tip)
{
    const int open = tip.indexOf('(');
    if (open < 0) return 0;
    QStringList params;
    QString current;
    QChar quote;
    int depth = 0;
    for (int i = open + 1; i < tip.size(); ++i)
    {
        const QChar c = tip[i];
        if (!quote.isNull())
        {
            current += c;
            if (c == quote) quote = QChar();
            continue;
        }
        if (c == '"' || c == '\'') { quote = c; current += c; continue; }
        if (c == '(' || c == '[' || c == '{') { ++depth; current += c; continue; }
        if (c == ')' || c == ']' || c == '}')
        {
            if (depth == 0) break;
            --depth;
            current += c;
            continue;
        }
        if (c == ',' && depth == 0) { params << current; current.clear(); continue; }
        current += c;
    }
    params << current;
    int n = 0;
    bool keywordOnly = false;
    for (QString p : params)
    {
        p = p.trimmed();
        if (p.isEmpty() || p == "/") continue;
        if (p.startsWith('*')) { keywordOnly = true; continue; }
        if (keywordOnly || p == "self" || p.contains('=') || p.contains("...")) continue;
        ++n;
    }
    return n;
}

void Script::insertCompletion(const QString& completion)
{
    if (m_completer->widget() != this)
    {
        return;
    }
    QTextCursor tc = textCursor();
    const int n = m_completer->completionPrefix().length();
    const bool section = completion == "SECTION" && atCommentHead(m_completer->completionPrefix());
    tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, n);
    tc.beginEditBlock();
    tc.insertText(completion);
    if (section)
    {
        // (a section has a title: the cursor stands where it goes)
        const QString rest = tc.block().text().mid(tc.positionInBlock());
        if (!rest.startsWith(' ')) tc.insertText(" ");
        else tc.movePosition(QTextCursor::Right);
        tc.endEditBlock();
        setTextCursor(tc);
        return;
    }

    // A function gets its brackets, with the cursor inside them (after them when it takes nothing);
    // typing ")" steps over the closing one.  Not when a "(" follows already, nor for a variable
    // that merely has a function's name
    static const QSet<QString> builtinCalls = {
        "range", "len", "print", "int", "float", "str", "list", "dict", "tuple", "set", "sum", "sorted",
        "enumerate", "zip", "round", "open", "isinstance", "reversed", "map", "filter", "any", "all",
        "abs", "min", "max", "bool", "type"};
    const auto tip = m_callTips.constFind(completion);
    const bool known = tip != m_callTips.constEnd() || builtinCalls.contains(completion);
    const bool onlyAVariable = !m_baseWords.contains(completion) && m_scriptWords.contains(completion);
    const QString line = tc.block().text();
    const int col = tc.positionInBlock();
    const bool opens = col < line.size() && line[col] == '(';
    bool call = false;
    QTextCursor firstHole;          // (the first placeholder of the call that was just written: selected, so that typing replaces it)
    if (known && !onlyAVariable && !opens && !inStringOrComment(line, col))
    {
        call = true;
        // The call as the library writes it (fieldes.completion): what it cannot do without is a placeholder after its name (`region=...`), every
        // other argument is there with its default, and one argument to a line when it does not fit -- the same call a menu entry writes
        QString written;
        if (m_support && tip != m_callTips.constEnd())
        {
            int indent = 0;
            while (indent < line.size() && line[indent] == ' ') ++indent;
            QJsonObject request;
            request["name"] = completion;
            request["column"] = col - int(completion.size());              // (where the name starts: it was just written)
            request["indent"] = indent;
            written = m_support("complete_call", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
        }
        // "name()" or "name(self)" in the tip: nothing to type inside
        bool noArguments = false;
        int required = 0;
        if (!written.isEmpty())
        {
            tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor, int(completion.size()));
            const int startPos = tc.selectionStart();
            tc.insertText(written);
            m_holes.clear();
            m_holeFirst = document()->findBlock(startPos).blockNumber();
            m_holeLast = tc.blockNumber();
            for (int at = written.indexOf("..."); at >= 0; at = written.indexOf("...", at + 3))
            {
                QTextCursor h(document());
                h.setPosition(startPos + at);
                h.setPosition(startPos + at + 3, QTextCursor::KeepAnchor);
                m_holes << h;
            }
            if (!m_holes.isEmpty()) firstHole = m_holes.first();
        }
        else if (tip != m_callTips.constEnd())
        {
            const QString t = tip.value();
            const int open = t.indexOf('(');
            if (open >= 0)
            {
                const QString rest = t.mid(open + 1).trimmed();
                noArguments = rest.startsWith(')') || rest.startsWith("self)");
            }
            required = requiredArguments(t);
        }
        if (!written.isEmpty())
        {
            // (written above)
        }
        else if (required > 0)
        {
            // Every argument the call cannot do without is written as a placeholder, `...`: the call reads complete, nothing throws an
            // error, and the run stops before it until each is replaced.  The first is selected; Tab goes to the next
            QStringList holes;
            for (int i = 0; i < required; ++i) holes << "...";
            const int open = tc.position();
            tc.insertText("(" + holes.join(", ") + ")");
            m_holes.clear();
            m_holeFirst = m_holeLast = tc.blockNumber();
            for (int i = 0; i < required; ++i)
            {
                QTextCursor h(document());
                h.setPosition(open + 1 + i * 5);
                h.setPosition(open + 1 + i * 5 + 3, QTextCursor::KeepAnchor);
                m_holes << h;
            }
            firstHole = m_holes.first();
        }
        else
        {
            tc.insertText("()");
            if (!noArguments) tc.movePosition(QTextCursor::Left);
        }
    }
    tc.endEditBlock();
    setTextCursor(firstHole.hasSelection() ? firstHole : tc);
    if (call && tip != m_callTips.constEnd()) showCallTip(completion);
}

bool Script::atCommentHead(const QString& prefix) const
{
    // The word being typed is the first of a comment: `#`, or `# `, then it
    const QTextCursor c = textCursor();
    const QString line = c.block().text();
    const int start = c.positionInBlock() - int(prefix.length());
    static const QRegularExpression head(R"(^\s*#\s?$)");
    return start >= 0 && head.match(line.left(start)).hasMatch();
}

void Script::triggerCompletion()
{
    QString owner;
    const QString prefix = textUnderCursorForCompletion(&owner);

    QStringList words;
    const QString lineBefore = textCursor().block().text().left(textCursor().positionInBlock());
    static const QRegularExpression importing(R"(^\s*(import|from)\s)");
    bool fromPython = false;
    if (m_support && (importing.match(lineBefore).hasMatch() || (!owner.isEmpty() && owner != "*" && !m_memberWords.contains(owner))))
    {
        QStringList imports;
        for (QTextBlock b = document()->begin(); b.isValid() && imports.size() < 400; b = b.next())
            if (importing.match(b.text()).hasMatch()) imports << b.text();
        QJsonObject request;
        request["before"] = lineBefore;
        request["source"] = imports.join('\n');
        const QString answer = m_support("complete_python", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
        for (const auto v : QJsonDocument::fromJson(answer.toUtf8()).array()) words << v.toString();
        fromPython = !words.isEmpty() || importing.match(lineBefore).hasMatch();
    }
    if (fromPython)
    {
        // (the words are Python's)
    }
    else if (!owner.isEmpty())
    {
        words = m_memberWords.value(owner, m_memberWords.value("*"));
    }
    else if (atCommentHead(prefix))
    {
        words = QStringList{"SECTION"};         // (what a comment can start with: a section of the script)
    }
    else
    {
        words = m_baseWords + m_scriptWords;
    }
    words.removeDuplicates();
    words.sort(Qt::CaseInsensitive);
    m_completionModel->setStringList(words);

    m_completer->setCompletionPrefix(prefix);
    if (m_completer->completionCount() == 0 ||
        (m_completer->completionCount() == 1 && m_completer->currentCompletion() == prefix))
    {
        m_completer->popup()->hide();
        return;
    }
    m_completer->popup()->setCurrentIndex(m_completer->completionModel()->index(0, 0));
    m_completer->popup()->setFont(document()->defaultFont());

    QRect cr = cursorRect();
    cr.translate(viewportMargins().left(), 0);
    cr.setWidth(m_completer->popup()->sizeHintForColumn(0) +
                m_completer->popup()->verticalScrollBar()->sizeHint().width() + 8);
    m_completer->complete(cr);
}

void Script::showCallTip(const QString& name)
{
    const auto tip = m_callTips.find(name);
    if (tip == m_callTips.end())
    {
        return;
    }
    QRect cr = cursorRect();
    cr.translate(viewportMargins().left(), 0);
    QToolTip::showText(mapToGlobal(cr.bottomLeft() + QPoint(0, 4)),
                       "<tt>" + tip.value().toHtmlEscaped() + "</tt>", this);
}

////////////////////////////////////////////////////////////////////////////////
// Go to definition

QString Script::wordAt(const QPoint& viewportPos, QTextCursor* range) const
{
    QTextCursor c = cursorForPosition(viewportPos);
    const QString line = c.block().text();
    int col = c.positionInBlock();

    // cursorForPosition snaps to the nearest gap; make sure the point
    // actually lies over text on this line
    const QRect r = cursorRect(c);
    if (std::abs(r.center().y() - viewportPos.y()) > r.height())
    {
        return QString();
    }

    int start = col, end = col;
    while (start > 0 && isIdentChar(line[start - 1])) --start;
    while (end < line.size() && isIdentChar(line[end])) ++end;
    if (start == end || line[start].isDigit())
    {
        return QString();
    }
    if (range)
    {
        *range = QTextCursor(c.block());
        range->setPosition(c.block().position() + start);
        range->setPosition(c.block().position() + end, QTextCursor::KeepAnchor);
    }
    return line.mid(start, end - start);
}

int Script::findDefinitionLine(const QString& name, int fromLine, bool onlyDefs) const
{
    const QString n = QRegularExpression::escape(name);
    const QRegularExpression defRe("^\\s*(?:def|class)\\s+" + n + "\\b");
    const QRegularExpression forRe("^\\s*for\\s+[^:]*\\b" + n + "\\b[^:]*\\bin\\b");
    const QRegularExpression importRe("^\\s*(?:from\\s+\\S+\\s+)?import\\s+.*\\b" + n + "\\b");
    const QRegularExpression withRe("^\\s*with\\s+.*\\bas\\s+" + n + "\\b");
    const QRegularExpression wordRe("\\b" + n + "\\b");
    const QRegularExpression targetsRe(R"(^\s*[\w\s,()\[\]]+$)");
    const QRegularExpression callLikeRe(R"(\w\s*\()");

    auto isDefinition = [&](const QString& line) {
        if (onlyDefs) return defRe.match(line).hasMatch();
        if (defRe.match(line).hasMatch() || forRe.match(line).hasMatch() ||
            importRe.match(line).hasMatch() || withRe.match(line).hasMatch())
        {
            return true;
        }
        // Plain / tuple assignment: the first bare '=' splits targets
        for (int i=0; i < line.size(); ++i)
        {
            if (line[i] == '#') return false;
            if (line[i] == '=' &&
                (i + 1 >= line.size() || line[i + 1] != '=') &&
                (i == 0 || !QString("=<>!+-*/%&|^:@").contains(line[i - 1])))
            {
                const QString lhs = line.left(i);
                return targetsRe.match(lhs).hasMatch() &&
                       !callLikeRe.match(lhs).hasMatch() &&
                       wordRe.match(lhs).hasMatch();
            }
        }
        return false;
    };

    int before = -1, after = -1;
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next())
    {
        if (isDefinition(b.text()))
        {
            if (b.blockNumber() <= fromLine) before = b.blockNumber();
            else if (after < 0) after = b.blockNumber();
        }
    }
    return before >= 0 ? before : after;
}

void Script::revealName(int line0, const QString& name)
{
    goToLine(line0);
    QTextBlock b = document()->findBlockByNumber(line0);
    if (!b.isValid()) return;
    QTextCursor c(b);
    const QRegularExpression wordRe("\\b" + QRegularExpression::escape(name) + "\\b");
    const auto m = wordRe.match(b.text());
    if (m.hasMatch())
    {
        c.setPosition(b.position() + m.capturedStart());
        c.setPosition(b.position() + m.capturedEnd(), QTextCursor::KeepAnchor);
    }
    else
    {
        c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    }
    setTextCursor(c);
}

QString Script::ownerBefore(const QString& line, int wordStart, int blockNumber)
{
    // "shape.max": the identifier in front of the dot ("*" for "(a + b).max")
    if (wordStart > 0 && line[wordStart - 1] == '.')
    {
        int end = wordStart - 1, start = end;
        while (start > 0 && isIdentChar(line[start - 1])) --start;
        return start < end ? line.mid(start, end - start) : QString("*");
    }
    if (blockNumber >= 0 && wordStart >= 0 && wordStart < line.size() && isIdentChar(line[wordStart]) && !line[wordStart].isDigit())
    {
        int end = wordStart;
        while (end < line.size() && isIdentChar(line[end])) ++end;
        int after = end;
        while (after < line.size() && line[after].isSpace()) ++after;
        const bool assigns = after < line.size() && line[after] == '=' && (after + 1 >= line.size() || line[after + 1] != '=');
        int before = wordStart - 1;
        while (before >= 0 && line[before].isSpace()) --before;
        const bool afterOpen = before < 0 || line[before] == '(' || line[before] == ',';
        if (assigns && afterOpen) return QString("@%1:%2").arg(blockNumber).arg(wordStart);
    }
    return QString();
}

bool Script::resolvable(const QString& name, const QString& owner)
{
    if (!m_resolver) return false;
    const QString key = owner + '.' + name;
    auto it = m_linkCache.find(key);
    if (it == m_linkCache.end())
    {
        it = m_linkCache.insert(key, !m_resolver(name, owner).isEmpty());
    }
    return it.value();
}

bool Script::goToDefinition(const QString& name, int fromLine, const QString& owner)
{
    if (name.isEmpty())
    {
        return false;
    }
    // In this file first: "x.name" can only be a method here, anything else may be a variable too (an owner that is "@line:column" is a name that may be the keyword of a call: it may be a variable as well)
    const int line = findDefinitionLine(name, fromLine, !owner.isEmpty() && !owner.startsWith('@'));
    static const QRegularExpression importLine(R"(^\s*(?:from\s+\S+\s+)?import\s)");
    const bool onImport = line >= 0 &&
        importLine.match(document()->findBlockByNumber(line).text()).hasMatch();
    if (line >= 0 && !onImport && line != fromLine)
    {
        revealName(line, name);
        return true;
    }
    // Another file: the editor knows which file this is and follows what it imports
    if (m_resolver)
    {
        const auto parts = m_resolver(name, owner).split('\t');
        if (parts.size() == 2)
        {
            emit(libraryDefinitionRequested(name, parts[0], parts[1].toInt()));
            return true;
        }
    }
    if (line >= 0 && line != fromLine)
    {
        revealName(line, name);     // (the import line itself, when the file behind it can't be read)
        return true;
    }
    const auto lib = m_libraryDefs.find(name);
    if (lib != m_libraryDefs.end())
    {
        const auto parts = lib.value().split('\t');
        if (parts.size() == 2)
        {
            emit(libraryDefinitionRequested(name, parts[0], parts[1].toInt()));
            return true;
        }
    }
    return false;
}

void Script::goToDefinitionAtCursor()
{
    QTextCursor c = textCursor();
    const QString line = c.block().text();
    int start = c.positionInBlock(), end = start;
    while (start > 0 && isIdentChar(line[start - 1])) --start;
    while (end < line.size() && isIdentChar(line[end])) ++end;
    goToDefinition(line.mid(start, end - start), c.blockNumber(), ownerBefore(line, start, c.blockNumber()));
}

////////////////////////////////////////////////////////////////////////////////
// Multi-cursor editing

void Script::selectNextOccurrence()
{
    QTextCursor c = textCursor();
    if (!c.hasSelection())
    {
        c.select(QTextCursor::WordUnderCursor);
        setTextCursor(c);
        return;
    }
    const QString needle = c.selectedText();

    // Search after the furthest cursor, wrapping around once
    int from = c.selectionEnd();
    for (const auto& x : m_extraCursors)
    {
        from = std::max(from, x.selectionEnd());
    }
    QTextCursor found = document()->find(needle, from, QTextDocument::FindCaseSensitively);
    if (found.isNull())
    {
        found = document()->find(needle, 0, QTextDocument::FindCaseSensitively);
    }
    if (found.isNull())
    {
        return;
    }
    auto same = [&](const QTextCursor& a) {
        return a.selectionStart() == found.selectionStart() &&
               a.selectionEnd() == found.selectionEnd();
    };
    if (same(c) || std::any_of(m_extraCursors.begin(), m_extraCursors.end(), same))
    {
        return;   // every occurrence already selected
    }
    m_extraCursors.append(c);
    setTextCursor(found);
    ensureBlockVisible(found.block());

    QList<QTextEdit::ExtraSelection> sels;
    for (const auto& x : m_extraCursors)
    {
        QTextEdit::ExtraSelection s;
        s.cursor = x;
        s.format.setBackground(palette().highlight().color().lighter(150));
        sels.append(s);
    }
    setSelections(SEL_MULTI, sels);
    viewport()->update();
}

void Script::setMultiCursors(const QList<QTextCursor>& cursors)
{
    if (cursors.isEmpty())
    {
        clearExtraCursors();
        return;
    }
    m_extraCursors = cursors.mid(0, cursors.size() - 1);
    setTextCursor(cursors.last());
    QList<QTextEdit::ExtraSelection> sels;
    for (const auto& x : m_extraCursors)
    {
        QTextEdit::ExtraSelection s;
        s.cursor = x;
        s.format.setBackground(palette().highlight().color().lighter(150));
        sels.append(s);
    }
    setSelections(SEL_MULTI, sels);
    viewport()->update();
}

void Script::clearExtraCursors()
{
    if (!m_extraCursors.isEmpty())
    {
        m_extraCursors.clear();
        setSelections(SEL_MULTI, {});
        viewport()->update();
    }
}

bool Script::handleMultiCursorKey(QKeyEvent* e)
{
    if (m_extraCursors.isEmpty())
    {
        return false;
    }
    const auto mods = e->modifiers() & ~(Qt::KeypadModifier | Qt::ShiftModifier);
    if (e->key() == Qt::Key_Escape)
    {
        clearExtraCursors();
        return true;
    }

    QList<QTextCursor> all = m_extraCursors;
    all.append(textCursor());

    auto apply = [&](auto fn) {
        QTextCursor main = textCursor();
        main.beginEditBlock();
        for (auto& c : all)
        {
            fn(c);
        }
        main.endEditBlock();
        setTextCursor(all.last());
        m_extraCursors = all.mid(0, all.size() - 1);
        QList<QTextEdit::ExtraSelection> sels;
        setSelections(SEL_MULTI, sels);
        viewport()->update();
    };

    if (e->key() == Qt::Key_Backspace && mods == 0)
    {
        apply([](QTextCursor& c){
            if (c.hasSelection()) c.removeSelectedText(); else c.deletePreviousChar(); });
        return true;
    }
    if (e->key() == Qt::Key_Delete && mods == 0)
    {
        apply([](QTextCursor& c){
            if (c.hasSelection()) c.removeSelectedText(); else c.deleteChar(); });
        return true;
    }
    const QString text = e->text();
    if (!text.isEmpty() && mods == 0 && text[0].isPrint())
    {
        apply([&](QTextCursor& c){ c.insertText(text); });
        return true;
    }
    if (e->key() == Qt::Key_Left || e->key() == Qt::Key_Right ||
        e->key() == Qt::Key_Home || e->key() == Qt::Key_End)
    {
        QTextCursor::MoveOperation op =
            e->key() == Qt::Key_Left ? QTextCursor::Left :
            e->key() == Qt::Key_Right ? QTextCursor::Right :
            e->key() == Qt::Key_Home ? QTextCursor::StartOfLine : QTextCursor::EndOfLine;
        const auto mode = (e->modifiers() & Qt::ShiftModifier)
            ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor;
        for (auto& c : all)
        {
            if (!c.hasSelection() || mode == QTextCursor::KeepAnchor ||
                op == QTextCursor::StartOfLine || op == QTextCursor::EndOfLine)
            {
                c.movePosition(op, mode);
            }
            else
            {   // Collapse the selection towards the arrow
                c.setPosition(op == QTextCursor::Left ? c.selectionStart()
                                                      : c.selectionEnd());
            }
        }
        setTextCursor(all.last());
        m_extraCursors = all.mid(0, all.size() - 1);
        setSelections(SEL_MULTI, {});
        viewport()->update();
        return true;
    }
    // Anything else (Enter, Up/Down, shortcuts...) ends multi-cursor mode
    clearExtraCursors();
    return false;
}

////////////////////////////////////////////////////////////////////////////////
// Events

bool Script::nextHole()
{
    // The placeholders of the call that was just completed that are still there, in the order of the text; the next one after the cursor
    for (int i = m_holes.size() - 1; i >= 0; --i)
        if (m_holes[i].selectedText() != "...") m_holes.removeAt(i);
    std::sort(m_holes.begin(), m_holes.end(), [](const QTextCursor& a, const QTextCursor& b) { return a.selectionStart() < b.selectionStart(); });
    const int here = textCursor().selectionEnd();
    for (const QTextCursor& h : m_holes)
    {
        if (h.selectionStart() < here) continue;
        setTextCursor(h);
        return true;
    }
    m_holes.clear();
    return false;
}

bool Script::fillPlaceholder(QKeyEvent* e)
{
    const QString typed = e->text();
    if (typed.size() != 1 || !typed[0].isPrint() || typed[0].isSpace() || (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) || !m_support) return false;
    QTextCursor c = textCursor();
    if (c.hasSelection())
    {
        if (c.selectedText() != "...") return false;
    }
    else
    {
        // (the cursor against the dots of an argument: what is typed there is what goes there)
        const QString line = c.block().text();
        const int col = c.positionInBlock();
        int at = -1;
        for (int s = std::max(0, col - 3); s <= col && s + 3 <= line.size(); ++s)
            if (line.mid(s, 3) == "...") { at = s; break; }
        if (at < 0 || inStringOrComment(line, at)) return false;
        const QString before = line.left(at).trimmed();
        if (!before.isEmpty() && !before.endsWith('=') && !before.endsWith('(') && !before.endsWith(',')) return false;
        c.setPosition(c.block().position() + at);
        c.setPosition(c.block().position() + at + 3, QTextCursor::KeepAnchor);
    }
    QTextCursor start = c;
    start.setPosition(c.selectionStart());
    QJsonObject request;
    request["source"] = toPlainText();
    request["line"] = start.blockNumber();
    request["col"] = start.positionInBlock();
    const QString kind = m_support("placeholder_kind", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
    const QChar ch = typed[0];
    QString open, close;
    if (kind == "str" && ch != '"' && ch != '\'') { open = "\""; close = "\""; }
    else if (kind == "list" && ch != '[') { open = "["; close = "]"; }
    else if (kind == "tuple" && ch != '(') { open = "("; close = ")"; }
    // (the dots are what is typed over, with or without marks round it)
    setTextCursor(c);
    if (open.isEmpty()) return false;
    c.insertText(open + typed + close);
    c.movePosition(QTextCursor::Left);
    setTextCursor(c);
    return true;
}

void Script::keyPressEvent(QKeyEvent* e)
{
    // Keys that the completion popup handles itself
    if (m_completer->popup()->isVisible())
    {
        switch (e->key())
        {
            case Qt::Key_Enter:
            case Qt::Key_Return:
            case Qt::Key_Escape:
            case Qt::Key_Tab:
            case Qt::Key_Backtab:
                e->ignore();
                return;
            default:
                break;
        }
    }

    // Tab goes on to the next placeholder of the call that was just completed
    if (e->key() == Qt::Key_Tab && e->modifiers() == Qt::NoModifier && !m_holes.isEmpty() && nextHole())
    {
        return;
    }

    if (handleMultiCursorKey(e))
    {
        return;
    }

    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    if (ctrl && e->key() == Qt::Key_Space)
    {
        triggerCompletion();
        return;
    }

    if (fillPlaceholder(e)) return;

    // Auto-close brackets (and step over an existing closing bracket)
    const QString typed = e->text();
    if (typed.size() == 1 && !ctrl && !(e->modifiers() & Qt::AltModifier))
    {
        const QChar ch = typed[0];
        QTextCursor c = textCursor();
        const QString line = c.block().text();
        const int col = c.positionInBlock();
        const QChar next = col < line.size() ? line[col] : QChar(' ');
        static const QString opens = "([{", closes = ")]}";
        // (the closing mark of a text is stepped over as a closing bracket is: a placeholder of a text is written with both)
        if ((closes.contains(ch) || (ch == '"' && inStringOrComment(line, col))) && next == ch && !c.hasSelection())
        {
            c.movePosition(QTextCursor::Right);
            setTextCursor(c);
            return;
        }
        const int k = opens.indexOf(ch);
        if (k >= 0 && !inStringOrComment(line, col) &&
            (next.isSpace() || closes.contains(next) || next == ',' || next == ':'))
        {
            c.beginEditBlock();
            // (a placeholder that is selected is what typing replaces: `vector=...` + typing `(` is `vector=(`, not `vector=(...)`)
            if (c.hasSelection() && c.selectedText() == QString("..."))
                c.removeSelectedText();
            if (c.hasSelection())
            {   // Wrap the selection
                const QString s = c.selectedText();
                c.insertText(QString(ch) + s + closes[k]);
            }
            else
            {
                c.insertText(QString(ch) + closes[k]);
                c.movePosition(QTextCursor::Left);
            }
            c.endEditBlock();
            setTextCursor(c);
            if (ch == '(')
            {
                QTextCursor t = textCursor();
                t.movePosition(QTextCursor::Left);
                const QString l = t.block().text();
                int end = t.positionInBlock(), start = end;
                while (start > 0 && isIdentChar(l[start - 1])) --start;
                showCallTip(l.mid(start, end - start));
            }
            return;
        }
    }
    // Backspace between an empty bracket pair deletes both
    if (e->key() == Qt::Key_Backspace && e->modifiers() == Qt::NoModifier)
    {
        QTextCursor c = textCursor();
        const QString line = c.block().text();
        const int col = c.positionInBlock();
        if (!c.hasSelection() && col > 0 && col < line.size())
        {
            const QString pair = line.mid(col - 1, 2);
            if (pair == "()" || pair == "[]" || pair == "{}")
            {
                c.beginEditBlock();
                c.deleteChar();
                c.deletePreviousChar();
                c.endEditBlock();
                return;
            }
        }
    }

    if (m_formatter)
    {
        m_formatter->keyPressEvent(this, e);
    }
    else
    {
        e->ignore();
    }
    if (!e->isAccepted())
    {
        QPlainTextEdit::keyPressEvent(e);
    }

    // Completion popup: shown while typing an identifier (2+ chars) or
    // right after "owner."; kept up to date on Backspace while open.
    QString owner;
    const QString prefix = textUnderCursorForCompletion(&owner);
    const QTextCursor tc = textCursor();
    const bool inStr = inStringOrComment(tc.block().text(), tc.positionInBlock());
    const bool identKey = !typed.isEmpty() &&
        (isIdentChar(typed[0]) || typed[0] == '.');
    const bool wanted = !owner.isEmpty() || prefix.length() >= 2;

    if (typed == "(" && !inStr)
    {
        // Call tip for "name(" when the bracket wasn't auto-closed
        const QString l = tc.block().text();
        int end = tc.positionInBlock() - 1, start = end;
        while (start > 0 && isIdentChar(l[start - 1])) --start;
        if (end > start) showCallTip(l.mid(start, end - start));
    }

    // (the first word of a comment: SECTION is offered from the first letter)
    const bool sectionHead = owner.isEmpty() && prefix.length() >= 1 && atCommentHead(prefix) &&
                             QString("SECTION").startsWith(prefix, Qt::CaseInsensitive);
    if (sectionHead && !ctrl && (identKey || (e->key() == Qt::Key_Backspace && m_completer->popup()->isVisible())))
    {
        triggerCompletion();
    }
    else if (identKey && !ctrl && !inStr && wanted)
    {
        triggerCompletion();
    }
    else if (e->key() == Qt::Key_Backspace && m_completer->popup()->isVisible() &&
             wanted && !inStr)
    {
        triggerCompletion();
    }
    else if (m_completer->popup()->isVisible())
    {
        m_completer->popup()->hide();
    }
}

void Script::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ControlModifier))
    {
        QTextCursor range;
        const QString w = wordAt(e->pos(), &range);
        if (!w.isEmpty() &&
            goToDefinition(w, range.blockNumber(),
                           ownerBefore(range.block().text(), range.selectionStart() - range.block().position(), range.blockNumber())))
        {
            setSelections(SEL_LINK, {});
            e->accept();
            return;
        }
    }
    if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::AltModifier))
    {
        // Alt+click adds a cursor
        m_extraCursors.append(textCursor());
        setTextCursor(cursorForPosition(e->pos()));
        viewport()->update();
        e->accept();
        return;
    }
    clearExtraCursors();
    QPlainTextEdit::mousePressEvent(e);
}

void Script::contextMenuEvent(QContextMenuEvent* e)
{
    // The rendered script answers a right-click on a line with the viewport's menu for the model the line defines (or the
    // menu of empty space on a line that defines none); text that is selected, and a right-click inside it, keep the text menu
    const QTextCursor at = cursorForPosition(e->pos());
    const QTextCursor sel = textCursor();
    const bool inSelection = sel.hasSelection() && at.position() >= sel.selectionStart() && at.position() <= sel.selectionEnd();
    if (!m_objectMenu || inSelection)
    {
        QPlainTextEdit::contextMenuEvent(e);
        return;
    }
    e->accept();
    emit objectMenuRequested(at.blockNumber(), e->globalPos());
}

void Script::mouseMoveEvent(QMouseEvent* e)
{
    // The documentation of the name under the mouse is shown as soon as the mouse rests on it (a moment, not the long wait of a tooltip)
    if (!(e->buttons() & Qt::LeftButton) && !(e->modifiers() & Qt::ControlModifier))
    {
        m_hoverPos = e->pos();
        m_hoverGlobal = e->globalPos();
        m_hoverTimer.start();
    }
    // Ctrl+hover shows go-to-definition links
    if (e->modifiers() & Qt::ControlModifier)
    {
        QTextCursor range;
        const QString w = wordAt(e->pos(), &range);
        const bool linkable = !w.isEmpty() &&
            (findDefinitionLine(w, range.blockNumber()) >= 0 ||
             resolvable(w, ownerBefore(range.block().text(),
                                       range.selectionStart() - range.block().position(), range.blockNumber())) ||
             m_libraryDefs.contains(w));
        if (linkable)
        {
            QTextEdit::ExtraSelection s;
            s.cursor = range;
            s.format.setFontUnderline(true);
            s.format.setForeground(Color::blue);
            setSelections(SEL_LINK, {s});
            viewport()->setCursor(Qt::PointingHandCursor);
        }
        else if (!m_layers[SEL_LINK].isEmpty())
        {
            setSelections(SEL_LINK, {});
            viewport()->setCursor(Qt::IBeamCursor);
        }
    }
    else if (!m_layers[SEL_LINK].isEmpty())
    {
        setSelections(SEL_LINK, {});
        viewport()->setCursor(Qt::IBeamCursor);
    }
    QPlainTextEdit::mouseMoveEvent(e);
}

void Script::focusOutEvent(QFocusEvent* e)
{
    if (!m_layers[SEL_LINK].isEmpty())
    {
        setSelections(SEL_LINK, {});
    }
    QPlainTextEdit::focusOutEvent(e);
}

bool Script::reformatCall(bool join)
{
    if (!m_support) return false;
    const QTextCursor c = textCursor();
    QJsonObject request;
    request["source"] = toPlainText();
    request["line"] = c.blockNumber();
    request["col"] = c.positionInBlock();
    request["mode"] = join ? "join" : "split";
    const QString answer = m_support("reformat_call", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
    const QJsonObject o = QJsonDocument::fromJson(answer.toUtf8()).object();
    if (o.isEmpty()) return false;
    const QJsonArray a = o["start"].toArray(), b = o["end"].toArray();
    const QTextBlock first = document()->findBlockByNumber(a[0].toInt()), last = document()->findBlockByNumber(b[0].toInt());
    if (!first.isValid() || !last.isValid()) return false;
    QTextCursor edit(document());
    edit.beginEditBlock();
    edit.setPosition(first.position() + a[1].toInt());
    edit.setPosition(last.position() + b[1].toInt(), QTextCursor::KeepAnchor);
    edit.insertText(o["text"].toString());
    edit.endEditBlock();
    return true;
}

void Script::selectRange(int line0, int col0, int length)
{
    QuietCursor quiet(m_programmatic);
    const QTextBlock b = document()->findBlockByNumber(line0);
    if (!b.isValid()) return;
    QTextCursor c(document());
    c.setPosition(b.position() + col0);
    c.setPosition(b.position() + col0 + length, QTextCursor::KeepAnchor);
    setTextCursor(c);
    ensureCursorVisible();
    setFocus();
}

bool Script::showDocAt(const QPoint& vp, const QPoint& global)
{
    QTextCursor range;
    const QString w = wordAt(vp, &range);
    if (w.isEmpty())
    {
        QToolTip::hideText();
        return false;
    }
    // (where the word is: the tooltip stays while the mouse is on it, and goes when it is not)
    QTextCursor from(document()), to(document());
    from.setPosition(range.selectionStart());
    to.setPosition(range.selectionEnd());
    const QRect a = cursorRect(from), b = cursorRect(to);
    const QRect word(viewport()->mapTo(this, QPoint(a.left(), a.top())), QSize(std::max(6, b.left() - a.left()), a.height()));
    QString html;
    const auto tip = m_callTips.find(w);
    if (tip != m_callTips.end())
    {
        html = "<tt>" + tip.value().toHtmlEscaped() + "</tt>";
    }
    else if (m_support)
    {
        // The name of an argument written in a call (`seed=` ...): what the documentation says of it, the default beside it
        const QTextBlock block = range.block();
        const int end = range.selectionEnd() - block.position();
        static const QRegularExpression equals(R"(^\s*=(?!=))");
        if (equals.match(block.text().mid(end)).hasMatch())
        {
            const QString source = toPlainText();
            const int col = range.selectionStart() - block.position() + 1;
            const QString key = QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Md5).toHex() + ":" +
                                QString::number(block.blockNumber()) + ":" + QString::number(col);
            auto cached = m_docCache.constFind(key);
            if (cached != m_docCache.constEnd())
            {
                html = *cached;
            }
            else
            {
                QJsonObject request;
                request["source"] = source;
                request["line"] = block.blockNumber();
                request["col"] = col;
                const QString answer = m_support("argument_doc", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)));
                const QJsonObject o = QJsonDocument::fromJson(answer.toUtf8()).object();
                if (!o.isEmpty())
                {
                    html = "<b>" + o["function"].toString().toHtmlEscaped() + "</b>(<b>" + o["name"].toString().toHtmlEscaped() + "</b>";
                    if (!o["default"].toString().isEmpty()) html += " = <tt>" + o["default"].toString().toHtmlEscaped() + "</tt>";
                    html += ")";
                    if (!o["text"].toString().isEmpty()) html += "<br>" + o["text"].toString().toHtmlEscaped();
                    html = "<div style='max-width: 420px'>" + html + "</div>";
                }
                if (m_docCache.size() > 400) m_docCache.clear();
                m_docCache.insert(key, html);
            }
        }
    }
    if (html.isEmpty())
    {
        QToolTip::hideText();
        return false;
    }
    if (QToolTip::isVisible() && QToolTip::text() == html) return true;         // (shown already: it is not drawn again)
    QToolTip::showText(global, html, this, word);
    return true;
}

bool Script::event(QEvent* e)
{
    // Keep Escape for ourselves (not the window's "cancel render") while
    // it has a local meaning: closing completions or extra cursors
    if (e->type() == QEvent::ShortcutOverride)
    {
        auto k = static_cast<QKeyEvent*>(e);
        if (k->key() == Qt::Key_Escape &&
            (!m_extraCursors.isEmpty() || m_completer->popup()->isVisible()))
        {
            e->accept();
            return true;
        }
    }
    // Hovering a documented library name shows its signature (the mouse resting on it shows it at once, see mouseMoveEvent; the tooltip's own
    // event, later, shows the same again)
    if (e->type() == QEvent::ToolTip)
    {
        auto he = static_cast<QHelpEvent*>(e);
        showDocAt(viewport()->mapFrom(this, he->pos()), he->globalPos());
        return true;
    }
    if (e->type() == QEvent::Leave) m_hoverTimer.stop();
    if (e->type() == QEvent::KeyRelease &&
        static_cast<QKeyEvent*>(e)->key() == Qt::Key_Control &&
        !m_layers[SEL_LINK].isEmpty())
    {
        setSelections(SEL_LINK, {});
        viewport()->setCursor(Qt::IBeamCursor);
    }
    return QPlainTextEdit::event(e);
}

}   // namespace FielDes
