/*
FielDes: field-driven design
Derived from Studio, a simple GUI for the libfive CAD kernel

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/
#include <cmath>
#include <cstdlib>
#include <limits>
#include <iostream>
#include <QElapsedTimer>
#include <cstdio>
#include <functional>
#include <memory>

#include <algorithm>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDirIterator>
#include <QSaveFile>
#include <QStandardPaths>
#include <QItemSelectionModel>
#include <QLocale>
#include <QKeyEvent>
#include <QLineEdit>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QDoubleValidator>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QWidgetAction>
#include <array>
#include <memory>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QGuiApplication>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include "fieldes/carddrag.hpp"
#include "fieldes/i18n.hpp"
#include "fieldes/modelling_suite.hpp"
#include "fieldes/scenetree.hpp"
#include "fieldes/color.hpp"
#include "fieldes/regionformat.hpp"
#include "fieldes/typeicons.hpp"

namespace FielDes {

namespace {

enum Role { ROLE_ITEM = Qt::UserRole, ROLE_TYPE, ROLE_PART, ROLE_KEY, ROLE_LINE, ROLE_RENAME };
// (COL_DOT is the last by number and the second on the screen: the orange dot of a model whose surfaces cannot be pulled)
enum Column { COL_NAME = 0, COL_EYE, COL_GIZMO, COL_LOCK, COL_CACHE, COL_ACTION, COL_RESET, COL_DELETE, COL_DOT };

const QColor kText(0xee, 0xe8, 0xd5);
const QColor kDim(0x93, 0xa1, 0xa1);
const QColor kCopy(0x82, 0xcc, 0x58);                  // (a drag that copies: it makes a reference)
const QString kGone = QStringLiteral("\x01gone");       // (a line of the script that is going to go)

// Small line-art icons, drawn at 2x for high-DPI screens
QIcon makeIcon(std::function<void(QPainter&)> draw)
{
    QPixmap px(32, 32);
    px.fill(Qt::transparent);
    QPainter p(&px);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2);
    draw(p);
    p.end();
    px.setDevicePixelRatio(2);
    return QIcon(px);
}

const QIcon& eyeIcon(bool open)
{
    static QIcon on = makeIcon([](QPainter& p) {
        p.setPen(QPen(kText, 1.3));
        QPainterPath eye;
        eye.moveTo(1.5, 8);
        eye.quadTo(8, 1.5, 14.5, 8);
        eye.quadTo(8, 14.5, 1.5, 8);
        p.drawPath(eye);
        p.setBrush(kText);
        p.drawEllipse(QPointF(8, 8), 2.2, 2.2);
    });
    static QIcon off = makeIcon([](QPainter& p) {
        QColor c = kDim;
        c.setAlpha(150);
        p.setPen(QPen(c, 1.3));
        QPainterPath eye;
        eye.moveTo(1.5, 8);
        eye.quadTo(8, 13, 14.5, 8);
        p.drawPath(eye);
        for (double x : {4.0, 8.0, 12.0})
        {
            p.drawLine(QPointF(x, 10.5), QPointF(x + (x - 8) * 0.15, 13));
        }
    });
    return open ? on : off;
}

// An import of a STEP file (the ones that have a cache to reset and parts to reimport; a mesh file has neither)
bool isStepImport(const QJsonObject& it)
{
    const QString p = it["path"].toString().toLower();
    return p.endsWith(".step") || p.endsWith(".stp");
}

bool isMeshImport(const QJsonObject& it)
{
    return QStringList{"stl", "obj", "ply", "off", "3mf", "glb", "gltf", "fbx", "dxf"}.contains(QFileInfo(it["path"].toString()).suffix().toLower());
}

const QIcon& reimportIcon()
{
    static QIcon i = makeIcon([](QPainter& p) {
        p.setPen(QPen(kText, 1.4));
        p.drawArc(QRectF(3, 3, 10, 10), 30 * 16, 290 * 16);
        QPainterPath head;
        head.moveTo(13.6, 2.8);
        head.lineTo(13.4, 7.2);
        head.lineTo(9.3, 5.8);
        head.closeSubpath();
        p.setBrush(kText);
        p.drawPath(head);
    });
    return i;
}

// The gizmo button: one of three icons for when the gizmo is shown -- the three axes of a move gizmo, with a pointer
// on them when it is shown by a click (the default: while the model is selected), dim and crossed out when it is
// never shown, and plain when it is always shown
const QIcon& modeIcon(const QString& mode)
{
    auto axes = [](QPainter& p, int alpha) {
        const QColor cols[3] = {QColor(0xdc, 0x32, 0x2f), QColor(0x74, 0xb8, 0x1f), QColor(0x26, 0x8b, 0xd2)};
        const QPointF c(7, 9);
        const QPointF ends[3] = {QPointF(14, 9), QPointF(7, 2), QPointF(2.5, 13.5)};
        for (int a = 0; a < 3; ++a)
        {
            QColor col = cols[a];
            col.setAlpha(alpha);
            p.setPen(QPen(col, 1.7, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(c, ends[a]);
        }
        QColor dot = kText;
        dot.setAlpha(alpha);
        p.setPen(Qt::NoPen);
        p.setBrush(dot);
        p.drawEllipse(c, 1.7, 1.7);
    };
    static QIcon always = makeIcon([=](QPainter& p) { axes(p, 255); });
    static QIcon click = makeIcon([=](QPainter& p) {
        axes(p, 255);
        // (the pointer of a click, at the lower right)
        QPolygonF arrow;
        arrow << QPointF(9.4, 8.6) << QPointF(9.4, 15.2) << QPointF(11.3, 13.4) << QPointF(12.7, 16.0)
              << QPointF(13.9, 15.4) << QPointF(12.6, 12.8) << QPointF(15.2, 12.6);
        p.setPen(QPen(QColor(0, 0, 0, 210), 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(255, 255, 255));
        p.drawPolygon(arrow);
    });
    static QIcon never = makeIcon([=](QPainter& p) {
        axes(p, 90);
        p.setPen(QPen(QColor(0xdc, 0x32, 0x2f), 1.7, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(2.5, 13.5), QPointF(13.5, 2.5));
    });
    return mode == "never" ? never : mode == "always" ? always : click;
}

// The lock button: a closed padlock in amber when the shape is locked (it cannot be dragged at all), an open one,
// dim, when it is not
const QIcon& lockIcon(bool locked)
{
    static QIcon closed = makeIcon([](QPainter& p) {
        const QColor amber(0xe0, 0xb0, 0x50);
        p.setPen(QPen(amber, 1.5, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(5, 2.2, 6, 7), 0, 180 * 16);
        p.drawLine(QPointF(5, 5.7), QPointF(5, 8));
        p.drawLine(QPointF(11, 5.7), QPointF(11, 8));
        QColor fill = amber;
        fill.setAlpha(150);
        p.setBrush(fill);
        p.setPen(QPen(amber, 1.2));
        p.drawRoundedRect(QRectF(3.2, 7.8, 9.6, 6.4), 1.5, 1.5);
    });
    static QIcon open = makeIcon([](QPainter& p) {
        QColor c = kDim;
        c.setAlpha(170);
        p.setPen(QPen(c, 1.4, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        // (the shackle lifted off on one side)
        p.drawArc(QRectF(5, 0.6, 6, 7), 0, 180 * 16);
        p.drawLine(QPointF(5, 4.1), QPointF(5, 6.2));
        c.setAlpha(60);
        p.setBrush(c);
        p.setPen(QPen(kDim, 1.1));
        p.drawRoundedRect(QRectF(3.2, 7.8, 9.6, 6.4), 1.5, 1.5);
    });
    return locked ? closed : open;
}

// A model with no numbers to pull its surfaces by gets them when it is selected, if they are no more than this many; a bigger one
// (an imported part can have a thousand) is not made draggable by its surfaces: it is marked with an orange dot, and its gizmo moves it
const int kAutoHandleNumbers = 120;

// Why a model's surfaces cannot be pulled, for the orange dot and the line under the tree: "" when they can (it has the numbers, or it
// is given them when it is selected), or when there is nothing to pull (a point, a field, a material).  `mesh`: a tessellated part
QString noDragReason(const QJsonObject& m, bool mesh)
{
    if (mesh)
        return T("Its surfaces cannot be dragged: it is a mesh (tessellated), which has no faces to pull. Its gizmo moves it.");
    if (!m.contains("var") || m["failed"].toBool() || m["kind"].toString() == "display" || m["kind"].toString() == "failed") return QString();
    if (m["has_var"].toBool() || m.contains("handles")) return QString();
    const int n = m["handle_count"].toInt();
    if (n <= 0) return QString();
    const int cap = m["handle_cap"].toInt();
    if (cap > 0 && n > cap)
        return T("Its surfaces cannot be dragged: %1 numbers place its faces, more than the %2 FielDes writes into a script. "
                       "Its gizmo moves it.").arg(n).arg(cap);
    if (n > kAutoHandleNumbers)
        return T("Its surfaces cannot be dragged: %1 numbers place its faces, and FielDes makes the surfaces of a model draggable "
                       "up to %2 numbers. Its gizmo moves it.").arg(n).arg(kAutoHandleNumbers);
    return QString();
}

const QIcon& dragDotIcon()
{
    static QIcon dot = makeIcon([](QPainter& p) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xf0, 0x90, 0x28));
        p.drawEllipse(QPointF(8, 8), 3.4, 3.4);
    });
    return dot;
}

// Where a click on the gizmo button (or the E key) goes: click, never, always, and round again
QString nextModeName(const QString& mode)
{
    return mode == "click" ? "never" : mode == "never" ? "always" : "click";
}

QString nextMode(const QJsonObject& t)
{
    return nextModeName(t["mode"].toString("click"));
}

// What a shape's gizmo button says and does.  Dragging a shape's surfaces is always possible, whatever the gizmo does
void setModeButton(QTreeWidgetItem* row, const QJsonObject& target)
{
    const QString mode = target["mode"].toString("click");
    row->setIcon(COL_GIZMO, modeIcon(mode));
    QString tip;
    if (mode == "never") tip = T("Gizmo: never shown");
    else if (mode == "always") tip = T("Gizmo: always shown");
    else tip = T("Gizmo: shown while the model is selected (click)");
    const QString surfaces = target["tessellated"].toBool()
        ? T("  ·  a mesh (tessellated): its faces cannot be dragged, the gizmo moves it")
        : T("  ·  its surfaces can always be dragged");
    row->setToolTip(COL_GIZMO, tip + surfaces + T("  ·  click: %1  ·  key E").arg(T(nextMode(target))));
}

// What a shape's lock button says and does
void setLockButton(QTreeWidgetItem* row, const QJsonObject& target)
{
    const bool locked = target.contains("locked");
    row->setIcon(COL_LOCK, lockIcon(locked));
    row->setToolTip(COL_LOCK, locked ? T("Locked: it cannot be dragged  ·  click to unlock  ·  key R")
                                     : T("Unlocked  ·  click to lock it (writes lock(x) under its definition)  ·  key R"));
}

// The render cache button: a stack of disks -- dim when the cache is off, filled when a shape's mesh is
// kept, green when the mesh on screen was read from it, amber when the shape cannot be kept
const QIcon& cacheIcon(const QString& state)
{
    auto make = [](QColor line, QColor fill) {
        return makeIcon([=](QPainter& p) {
            p.setPen(QPen(line, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(fill);
            p.drawRect(QRectF(3, 3, 10, 10));
            p.setBrush(Qt::NoBrush);
            p.drawLine(QPointF(3, 6.4), QPointF(13, 6.4));
            p.drawLine(QPointF(3, 9.6), QPointF(13, 9.6));
            p.setBrush(line);
            p.setPen(Qt::NoPen);
            p.drawEllipse(QPointF(10.6, 4.7), 0.7, 0.7);
            p.drawEllipse(QPointF(10.6, 8.0), 0.7, 0.7);
            p.drawEllipse(QPointF(10.6, 11.3), 0.7, 0.7);
        });
    };
    QColor off = kDim;
    off.setAlpha(120);
    QColor blue(0x26, 0x8b, 0xd2), green(0x74, 0xb8, 0x1f), amber(0xe0, 0xb0, 0x50);
    QColor blueFill = blue, greenFill = green, amberFill = amber;
    blueFill.setAlpha(60);
    greenFill.setAlpha(60);
    amberFill.setAlpha(50);
    static QIcon iOff = make(off, Qt::transparent);
    static QIcon iOn = make(blue, blueFill);
    static QIcon iRead = make(green, greenFill);
    static QIcon iNo = make(amber, amberFill);
    if (state == "on" || state == "kept") return iOn;
    if (state == "read") return iRead;
    if (state == "no") return iNo;
    return iOff;
}

const QIcon& resetIcon()
{
    static QIcon i = makeIcon([](QPainter& p) {         // an arrow turning back
        p.setPen(QPen(kText, 1.4));
        p.drawArc(QRectF(3, 3, 10, 10), 120 * 16, -290 * 16);
        QPainterPath head;
        head.moveTo(2.4, 2.8);
        head.lineTo(2.6, 7.2);
        head.lineTo(6.7, 5.8);
        head.closeSubpath();
        p.setBrush(kText);
        p.drawPath(head);
    });
    return i;
}

const QIcon& deleteIcon()
{
    static QIcon i = makeIcon([](QPainter& p) {         // a bin
        p.setPen(QPen(kText, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(3, 4.5), QPointF(13, 4.5));
        p.drawLine(QPointF(6.5, 4.5), QPointF(6.5, 2.8));
        p.drawLine(QPointF(6.5, 2.8), QPointF(9.5, 2.8));
        p.drawLine(QPointF(9.5, 2.8), QPointF(9.5, 4.5));
        QPainterPath can;
        can.moveTo(4.3, 4.5);
        can.lineTo(5, 13.2);
        can.lineTo(11, 13.2);
        can.lineTo(11.7, 4.5);
        p.drawPath(can);
        p.drawLine(QPointF(6.9, 6.5), QPointF(7.1, 11));
        p.drawLine(QPointF(9.1, 6.5), QPointF(8.9, 11));
    });
    return i;
}

const QIcon& kindIcon(const QString& kind, bool failed)
{
    static QIcon importI = makeIcon([](QPainter& p) {       // box
        p.setPen(QPen(QColor(0x2a, 0xa1, 0x98), 1.3));
        p.drawRect(QRectF(3, 5, 8, 8));
        p.drawLine(QPointF(3, 5), QPointF(6, 2));
        p.drawLine(QPointF(11, 5), QPointF(14, 2));
        p.drawLine(QPointF(6, 2), QPointF(14, 2));
        p.drawLine(QPointF(14, 2), QPointF(14, 10));
        p.drawLine(QPointF(11, 13), QPointF(14, 10));
    });
    static QIcon shapeI = makeIcon([](QPainter& p) {        // solid
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xcb, 0xa8, 0x8a));
        p.drawEllipse(QPointF(8, 8), 5, 5);
    });
    static QIcon displayI = makeIcon([](QPainter& p) {      // expression
        p.setPen(QPen(QColor(0xcb, 0xa8, 0x8a), 1.3));
        QPolygonF d({QPointF(8, 2.5), QPointF(13.5, 8), QPointF(8, 13.5), QPointF(2.5, 8)});
        p.drawPolygon(d);
    });
    static QIcon failedI = makeIcon([](QPainter& p) {       // cross
        p.setPen(QPen(QColor(0xdc, 0x32, 0x2f), 2));
        p.drawLine(QPointF(4, 4), QPointF(12, 12));
        p.drawLine(QPointF(12, 4), QPointF(4, 12));
    });
    static QIcon partI = makeIcon([](QPainter& p) {         // small cube
        p.setPen(QPen(QColor(0x2a, 0xa1, 0x98), 1.2));
        p.drawRect(QRectF(4, 5, 7, 7));
        p.drawLine(QPointF(4, 5), QPointF(6.5, 2.5));
        p.drawLine(QPointF(6.5, 2.5), QPointF(13.5, 2.5));
        p.drawLine(QPointF(11, 5), QPointF(13.5, 2.5));
        p.drawLine(QPointF(13.5, 2.5), QPointF(13.5, 9.5));
        p.drawLine(QPointF(11, 12), QPointF(13.5, 9.5));
    });
    static QIcon partMeshI = makeIcon([](QPainter& p) {     // a triangle cut into triangles: a part that is a mesh (tessellated)
        const QColor amber(0xe0, 0xa0, 0x50);
        p.setPen(QPen(amber, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(0xe0, 0xa0, 0x50, 40));
        p.drawPolygon(QPolygonF({QPointF(8, 2.3), QPointF(13.9, 12.7), QPointF(2.1, 12.7)}));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(QPolygonF({QPointF(5.05, 7.5), QPointF(10.95, 7.5), QPointF(8, 12.7)}));
    });
    static QIcon partEmptyI = makeIcon([](QPainter& p) {    // a dashed outline: a body the file lists and gives no surface
        QColor c = kDim;
        c.setAlpha(150);
        QPen pen(c, 1.1, Qt::DashLine);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(3.2, 3.2, 9.6, 9.6), 1.5, 1.5);
    });
    static QIcon settingsI = makeIcon([](QPainter& p) {     // sliders
        p.setPen(QPen(kDim, 1.3));
        for (int i=0; i < 3; ++i)
        {
            const double y = 4 + i * 4;
            p.drawLine(QPointF(2.5, y), QPointF(13.5, y));
            p.setBrush(kDim);
            p.drawEllipse(QPointF(4 + i * 3.5, y), 1.6, 1.6);
        }
    });
    if (kind == "part_empty") return partEmptyI;
    if (failed) return failedI;
    if (kind == "import") return importI;
    if (kind == "part") return partI;
    if (kind == "part_mesh") return partMeshI;
    if (kind == "display") return displayI;
    if (kind == "settings") return settingsI;
    return shapeI;
}

QString sizeText(const QJsonArray& b)
{
    if (b.size() != 2) return QString();
    const auto lo = b[0].toArray(), hi = b[1].toArray();
    QStringList dims;
    for (int i=0; i < 3; ++i)
    {
        dims << QString::number(hi[i].toDouble() - lo[i].toDouble(), 'g', 3);
    }
    return dims.join(QString(" ") + QChar(0x00d7) + " ");
}

QString keyOf(const QJsonObject& it)
{
    const QString kind = it["kind"].toString();
    if (it.contains("var")) return kind + ":" + it["var"].toString();
    if (it.contains("list_var")) return kind + ":" + it["list_var"].toString();
    return kind + ":" + it["label"].toString();
}

QString md5Hex(const QString& text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Md5).toHex());
}

// The item of the scene that is on `line` (1-based) and is called `var`, changed by `f` (nothing happens when there is none)
void patchAt(QJsonObject& scene, int line, const QString& var, const std::function<void(QJsonObject&)>& f)
{
    QJsonArray items = scene["items"].toArray();
    for (int i = 0; i < items.size(); ++i)
    {
        QJsonObject o = items[i].toObject();
        if (o["line"].toInt() != line || o["var"].toString() != var) continue;
        f(o);
        items[i] = o;
        scene["items"] = items;
        return;
    }
}

// What showing or hiding a model does to its item: its line that shows it (`x`) is, or is not, a `# hidden: x` line.  The lines are
// where the edit put them already; a model that had no such line gets one right under its definition
void patchVisible(QJsonObject& o, bool show)
{
    // (the number is copied out first: o["a"] = o["b"] inserts a key while it holds a reference into the same object)
    if (show)
    {
        if (o.contains("hidden_line"))
        {
            const int line = o["hidden_line"].toInt();
            o.remove("hidden_line");
            o["display_line"] = line;
        }
        else
        {
            const int line = o["end_line"].toInt() + 1;
            o["display_line"] = line;
        }
        o["visible"] = true;
    }
    else
    {
        if (o.contains("display_line"))
        {
            const int line = o["display_line"].toInt();
            o.remove("display_line");
            o["hidden_line"] = line;
        }
        o["visible"] = false;
    }
}

// A statement `name = fn(name)` that the edit put on `line` (1-based), as the scene describes the statements of that kind
QJsonObject statementInfo(int line, const QString& var, const QString& fn, const QString& argsText, const QString& indent)
{
    const QString text = var + " = " + fn + "(" + var + argsText + ")";
    const int col = indent.size() + var.size() + 3;                     // (where the call starts: after `name = `)
    QJsonObject c;
    c["line"] = line;
    c["end_line"] = line;
    c["call"] = QJsonArray{line, col, line, int(indent.size() + text.size())};
    c["text"] = text;
    return c;
}

QStringList namesShown(const QString& text)
{
    static const QRegularExpression list(R"(^\s*[\[\(]?\s*([A-Za-z_]\w*(?:\s*,\s*[A-Za-z_]\w*)+)\s*,?\s*[\]\)]?\s*(?:#.*)?$)");
    const auto m = list.match(text);
    if (!m.hasMatch()) return QStringList();
    QStringList names = m.captured(1).split(',');
    for (auto& n : names) n = n.trimmed();
    return names;
}

QString hiddenText(const QString& line, const QString& var, const QString& indent)
{
    QStringList names = namesShown(line);
    if (!names.contains(var)) return indent + "# hidden: " + line.trimmed();
    names.removeAll(var);
    return indent + names.join(", ") + "\n" + indent + "# hidden: " + var;
}

// Whether `text` is the line the rows mean by `kind` for the model `var` (see ScenePanel::lineIs)
bool lineMatches(const QString& text, const QString& var, const QString& kind)
{
    const QString name = QRegularExpression::escape(var);
    QString pattern;
    if (kind == "display")
    {
        if (namesShown(text).contains(var)) return true;
        pattern = "^\\s*" + name + "\\s*(?:#.*)?$";
    }
    else if (kind == "hidden")
    {
        pattern = "^\\s*(?:#\\s*hidden:\\s?)+" + name + "\\s*(?:#.*)?$";
    }
    else if (kind == "definition")
    {
        // (a statement of the model that is none of the ones that edit it: its name stands on the left of the =)
        for (const char* fn : {"lock", "place", "handles", "render_cache", "custom_resolution"})
        {
            if (lineMatches(text, var, QString::fromLatin1(fn))) return false;
        }
        // (it may be one of several targets: `a = b = f()`; what stands between its name and the next = is no call, no comparison.  Or one of
        // the names of a destructuring target -- `part, (lo, hi) = parts[0]`, `a, *rest = items` -- which has only names, commas, brackets
        // and stars on the left of its =)
        pattern = "^[^#]*?\\b" + name + "\\b[^#=()\\[\\]]*=(?!=)"
                  "|^\\s*[\\w\\s,()\\[\\]*]*\\b" + name + "\\b[\\w\\s,()\\[\\]*]*=(?!=)";
    }
    else
    {
        // (the call may be laid out over lines: the name of the model is on its first line, or the line ends with the parenthesis)
        pattern = "^\\s*" + name + "\\s*=\\s*(?:[A-Za-z_][\\w.]*\\.)?" + kind + "\\(\\s*(?:" + name + "\\b|(?:#.*)?$)";
    }
    return QRegularExpression(pattern).match(text).hasMatch();
}

// The program and the library that make a scene and read it: a tree that was kept by other ones is not shown (it would be built by
// other rules than the ones the next run follows)
QString sceneCacheStamp()
{
    static QString stamp;
    if (!stamp.isEmpty()) return stamp;
    qint64 newest = QFileInfo(QCoreApplication::applicationFilePath()).lastModified().toMSecsSinceEpoch();
    QDirIterator it(QDir(QCoreApplication::applicationDirPath()).filePath("python/fieldes"), QStringList{"*.py"}, QDir::Files,
                    QDirIterator::Subdirectories);
    int count = 0;
    while (it.hasNext())
    {
        it.next();
        newest = std::max(newest, it.fileInfo().lastModified().toMSecsSinceEpoch());
        ++count;
    }
    stamp = "1-" + QString::number(count) + "-" + QString::number(newest, 36);
    return stamp;
}

// Index of the parenthesis closing the one at `open`, skipping over string
// literals (plain, raw and triple-quoted); -1 if there is none
int matchingParen(const QString& s, int open)
{
    int depth = 0;
    for (int i=open; i < s.size(); ++i)
    {
        const QChar c = s[i];
        if (c == '"' || c == '\'')
        {
            // Raw string if the prefix letters include r / R
            bool raw = false;
            for (int k=i - 1; k >= 0 && s[k].isLetter(); --k)
            {
                raw |= (s[k] == 'r' || s[k] == 'R');
            }
            const bool triple = s.mid(i, 3) == QString(3, c);
            const QString close = triple ? QString(3, c) : QString(c);
            int j = i + close.size();
            while (j < s.size())
            {
                if (!raw && s[j] == '\\') { j += 2; continue; }
                if (s.mid(j, close.size()) == close) break;
                ++j;
            }
            i = j + close.size() - 1;
            continue;
        }
        if (c == '#')
        {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}')
        {
            if (--depth == 0) return i;
        }
    }
    return -1;
}

bool boxesOverlap(const QJsonArray& a, const QJsonArray& b)
{
    if (a.size() != 2 || b.size() != 2) return true;
    for (int i=0; i < 3; ++i)
    {
        if (a[1].toArray()[i].toDouble() < b[0].toArray()[i].toDouble() ||
            b[1].toArray()[i].toDouble() < a[0].toArray()[i].toDouble())
        {
            return false;
        }
    }
    return true;
}

QString boxLiteral(const QJsonArray& b)
{
    QStringList pts;
    for (int k=0; k < 2; ++k)
    {
        QStringList c;
        for (auto v : b[k].toArray()) c << QString::number(v.toDouble(), 'g', 4);
        pts << "(" + c.join(", ") + ")";
    }
    return "(" + pts.join(", ") + ")";
}

// Whether two texts begin alike, as far as the shorter goes (white space made one space, at most 12 characters): a statement that runs over several lines has all of its text in its row, and
// the script has only its first line there -- an edit made from the row must still find the statement
bool beginAlike(const QString& a, const QString& b)
{
    const QString x = a.simplified(), y = b.simplified();
    const int n = std::min(std::min(int(x.size()), int(y.size())), 12);
    return n > 0 && x.left(n) == y.left(n);
}

QString indentOf(const QString& line)
{
    int i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    return line.left(i);
}

// The icon of a row of the model tree: what kind of thing the statement makes (its colour and shape), a failed one a cross
QIcon itemIcon(const QJsonObject& it, bool failed)
{
    if (failed) return kindIcon(it["kind"].toString(), true);
    const QString kind = it["kind"].toString();
    if (kind == "import") return TypeIcons::icon("import");
    const QString type = it["type"].toString();
    // (a primitive has the picture of what it is -- a sphere a ball, a torus a ring --, anything else the picture of its kind)
    if (!type.isEmpty()) return TypeIcons::icon(type, it.contains("block"), it["domain"].toString(), it["glyph"].toString());
    return kindIcon(kind, false);
}

// The icon of a placeholder row: a dashed box with three dots, in the colour of what is missing
QIcon holeIcon()
{
    static QIcon icon;
    if (!icon.isNull()) return icon;
    const qreal dpr = 2.0;
    QPixmap pm(int(16 * dpr), int(16 * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c(0xf0, 0xa0, 0x40);
    p.setPen(QPen(c, 1.3, Qt::DashLine));
    p.drawRoundedRect(QRectF(1.5, 4.0, 13, 8), 2, 2);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    for (int i = 0; i < 3; ++i) p.drawEllipse(QPointF(4.8 + i * 3.2, 8), 1.0, 1.0);
    p.end();
    icon = QIcon(pm);
    return icon;
}

// The icon of an argument row: a small value tag (a bar with a dot), dim: an argument is what the call is written with
QIcon argIcon()
{
    static QIcon icon;
    if (!icon.isNull()) return icon;
    const qreal dpr = 2.0;
    QPixmap pm(int(16 * dpr), int(16 * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c(0x93, 0xa1, 0xa1);
    p.setPen(QPen(c, 1.3));
    p.drawLine(QPointF(2.5, 8), QPointF(8.2, 8));
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(QPointF(11.4, 8), 2.3, 2.3);
    p.end();
    icon = QIcon(pm);
    return icon;
}

// How far a label in a widget laid over a row (the custom_resolution row) is moved right, so that it is level with the text of the argument rows beside it (measured in window t352:
// at 3 px it was 4 px left of them)
constexpr int kArgTextIndent = 7;

// The icon of a section: a rule with a dot, the heading of what follows
QIcon sectionIcon()
{
    static QIcon icon;
    if (!icon.isNull()) return icon;
    const qreal dpr = 2.0;
    QPixmap pm(int(16 * dpr), int(16 * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c(0x2a, 0xa1, 0x98);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(QPointF(3.6, 8), 2.3, 2.3);
    p.setPen(QPen(c, 1.7, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(7.6, 8), QPointF(14.2, 8));
    p.end();
    icon = QIcon(pm);
    return icon;
}

// The icon of a row of plain Python: the kind of block in two letters on a violet tile; inside a block a name is a dot (full: it is assigned, a parameter, a loop's variable;
// hollow: it is only read there), a branch (else, except ...) a short line
QIcon pythonIcon(const QString& kind)
{
    static QHash<QString, QIcon> cache;
    if (cache.contains(kind)) return cache.value(kind);
    const qreal dpr = 2.0;
    QPixmap pm(int(16 * dpr), int(16 * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor violet(0x6c, 0x71, 0xc4);
    static const QHash<QString, QString> letters = {{"if", "if"}, {"for", "fo"}, {"while", "wh"}, {"with", "wi"}, {"try", "tr"},
                                                    {"def", "df"}, {"class", "cl"}, {"match", "ma"}};
    if (letters.contains(kind))
    {
        p.setPen(QPen(violet, 1.3));
        p.setBrush(QColor(violet.red(), violet.green(), violet.blue(), 50));
        p.drawRoundedRect(QRectF(1.2, 2.2, 13.6, 11.6), 2.5, 2.5);
        QFont f = p.font();
        f.setPixelSize(8);
        f.setBold(true);
        p.setFont(f);
        p.setPen(violet.lighter(150));
        p.drawText(QRectF(1.2, 2.2, 13.6, 11.6), Qt::AlignCenter, letters.value(kind));
    }
    else if (kind == "uses")
    {
        p.setPen(QPen(violet, 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(8, 8), 2.6, 2.6);
    }
    else if (kind == "branch")
    {
        p.setPen(QPen(violet, 1.7, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(3.5, 8), QPointF(12.5, 8));
    }
    else
    {
        p.setPen(Qt::NoPen);
        p.setBrush(violet);
        p.drawEllipse(QPointF(8, 8), 2.6, 2.6);
    }
    p.end();
    QIcon icon(pm);
    cache.insert(kind, icon);
    return icon;
}

// The icon of a shadow: the icon of the model it stands for, half transparent
QIcon fadedIcon(const QIcon& icon)
{
    QIcon out;
    for (const QSize& size : {QSize(16, 16), QSize(32, 32)})
    {
        const QPixmap src = icon.pixmap(size);
        if (src.isNull()) continue;
        QPixmap dst(src.size());
        dst.setDevicePixelRatio(src.devicePixelRatio());
        dst.fill(Qt::transparent);
        QPainter p(&dst);
        p.setOpacity(0.42);
        p.drawPixmap(0, 0, src);
        out.addPixmap(dst);
    }
    return out;
}

// The models a call is given as its own arguments (not those used deeper in it, nor those given by keyword)
QStringList directInputs(const QJsonObject& stmt)
{
    QStringList out;
    for (const auto iv : stmt["inputs"].toArray())
    {
        const auto in = iv.toObject();
        if (in["deep"].toBool() || in.contains("keyword")) continue;
        out << in["name"].toString();
    }
    return out;
}

// Whether every one of these models is a field (a field can take the place of a number written in a call)
bool allFields(const QList<QJsonObject>& models)
{
    if (models.isEmpty()) return false;
    for (const auto& m : models)
    {
        if (m["type"].toString() != "field") return false;
    }
    return true;
}

// Whether a drop of these models on `target` is for the REGION of a condition: a body, a surface or a field dropped on a support, a load or a
// thermal or flow condition becomes (part of) the place it acts -- `fixed(region)`.  A field is a region only where the condition has no
// plain number a field would take the place of (a temperature, a coefficient: those keep the field as their value)
bool regionDrop(const QJsonObject& target, const QList<QJsonObject>& models)
{
    if (target["type"].toString() != "conditions" || models.isEmpty() || target["failed"].toBool()) return false;
    bool fields = true;
    for (const auto& m : models)
    {
        const QString type = m["type"].toString();
        if (!(type == "solid" || type == "profile" || type == "surface" || type == "field" || type == "lattice")) return false;
        if (type != "field") fields = false;
    }
    if (target["region_args"].toArray().isEmpty()) return false;        // (the call has no region written: nothing to put the model beside)
    if (fields)
    {
        for (const auto nv : target["numbers"].toArray())
        {
            const auto n = nv.toObject();
            if (n["label"].toString().contains('[') || n["discrete"].toBool()) continue;
            return false;               // (a plain number: the field is its value, as it always was)
        }
    }
    return true;
}

// Whether every one of these models is a point (a point reads as its coordinates, so it can take the place of a position
// written as a tuple in a call: distance_to_point((0, 0, 0)) -> distance_to_point(anchor))
bool allPoints(const QList<QJsonObject>& models)
{
    if (models.isEmpty()) return false;
    for (const auto& m : models)
    {
        if (m["type"].toString() != "point") return false;
    }
    return true;
}

// The `# shadow: a, b` comment at the end of a statement: the models it holds a REFERENCE to without being their first user. A
// A Ctrl+drag of a model that nothing else uses writes it, so that the model stays where it is (a top-level row) and the statement
// shows a shadow of it; without it the statement would be the model's first user, and the model would move under it
const QRegularExpression& shadowComment()
{
    static const QRegularExpression re(R"(#\s*shadow:\s*([A-Za-z_]\w*(?:\s*,\s*[A-Za-z_]\w*)*))");
    return re;
}

// `name` put into the shadow comment of a line (a comment is added at its end when there is none)
QString markShadow(const QString& line, const QString& name)
{
    const auto m = shadowComment().match(line);
    if (!m.hasMatch()) return line + "  # shadow: " + name;
    QStringList names = m.captured(1).split(",");
    for (auto& n : names) n = n.trimmed();
    if (names.contains(name)) return line;
    return line.left(m.capturedEnd(1)) + ", " + name + line.mid(m.capturedEnd(1));
}

// `name` taken out of the shadow comment of a line (the comment goes with its last name)
QString unmarkShadow(const QString& line, const QString& name)
{
    const auto m = shadowComment().match(line);
    if (!m.hasMatch()) return line;
    QStringList names = m.captured(1).split(",");
    for (auto& n : names) n = n.trimmed();
    if (!names.contains(name)) return line;
    names.removeAll(name);
    QString out = line.left(m.capturedStart(0));
    if (names.isEmpty())
    {
        while (out.endsWith(' ')) out.chop(1);
        return out + line.mid(m.capturedEnd(0));
    }
    return out + "# shadow: " + names.join(", ") + line.mid(m.capturedEnd(0));
}

// What a model may be swapped for another of: a field for a field, a body (3D or 2D) for a body, any other kind for its own
QString typeClass(const QString& type)
{
    return type == "solid" || type == "profile" || type == "lattice" ? QString("shape") : type;
}

// The editor of a name in the tree: only the rows of a variable have one (a double click), and what is typed goes to the panel
// (which renames the variable in the script), not into the row's text
class RenameDelegate : public QStyledItemDelegate
{
public:
    std::function<void(const QModelIndex&, const QString&)> renamed;
    // (every key: the script is renamed as the name is typed)
    std::function<void(const QModelIndex&, const QString&)> typed;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        if (index.data(ROLE_RENAME).toString().isEmpty() && index.data(ROLE_TYPE).toString() != "section") return nullptr;
        auto e = new QLineEdit(parent);
        e->setText(index.data(ROLE_RENAME).toString());
        const QPersistentModelIndex where(index);
        connect(e, &QLineEdit::textEdited, e, [this, where](const QString& text) {
            if (typed && where.isValid()) typed(where, text);
        });
        e->setFrame(false);
        // (opaque, and as wide as the row: the name that is being replaced must not show through or stick out behind it)
        e->setAutoFillBackground(true);
        e->setStyleSheet("QLineEdit { background: #0b3240; color: #eee8d5; border: 1px solid #268bd2;"
                         " border-radius: 2px; selection-background-color: #268bd2; font-size: 8.5pt; }");
        e->selectAll();
        return e;
    }
    void setEditorData(QWidget*, const QModelIndex&) const override {}
    // (an argument, a placeholder or a resolution is "name = value": when the row is too narrow for all of it, it is the end of the value that goes
    // -- the name is what the row is for --, not the middle of the whole text as for the name of a model)
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        const QString type = index.data(ROLE_TYPE).toString();
        if (type == "arg" || type == "hole" || type == "setting") option->textElideMode = Qt::ElideRight;
    }
    void setModelData(QWidget* editor, QAbstractItemModel*, const QModelIndex& index) const override
    {
        if (renamed) renamed(index, static_cast<QLineEdit*>(editor)->text());
    }
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        editor->setGeometry(option.rect.adjusted(18, 0, 0, 0));       // (after the icon; the icon stays)
        editor->raise();
    }
};

// The columns of the buttons have no editor
class NoEditDelegate : public QStyledItemDelegate
{
public:
    QWidget* createEditor(QWidget*, const QStyleOptionViewItem&, const QModelIndex&) const override { return nullptr; }
};

// A column of buttons that no row has a button in takes no room.  The name column is what is left of the panel after the columns of the buttons, and the three that belong to an
// imported part -- the cache, reimport, reset -- are empty for a model made in the script: 60 pixels of a panel that can be 220 wide, which is the room of the name (in the tour's
// Rename step the rows showed their buttons and no name at all)
static void fitButtonColumns(QTreeWidget* tree)
{
    for (int c : {int(COL_CACHE), int(COL_ACTION), int(COL_RESET)})
    {
        bool used = false;
        for (QTreeWidgetItemIterator i(tree); *i && !used; ++i)
            used = !(*i)->icon(c).isNull() || tree->itemWidget(*i, c) != nullptr;
        tree->setColumnHidden(c, !used);
    }
}

class ResultDragFilter : public QObject
{
public:
    explicit ResultDragFilter(QObject* parent) : QObject(parent) {}
    std::function<void(const QPoint&)> begin, move, end;
protected:
    bool eventFilter(QObject* obj, QEvent* e) override
    {
        switch (e->type())
        {
        case QEvent::MouseButtonPress:
            if (static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton)
            {
                m_press = static_cast<QMouseEvent*>(e)->globalPos();
                m_down = true;
                m_dragging = false;
            }
            break;
        case QEvent::MouseMove:
        {
            auto* m = static_cast<QMouseEvent*>(e);
            if (!m_down || !(m->buttons() & Qt::LeftButton)) break;
            if (!m_dragging && (m->globalPos() - m_press).manhattanLength() >= QApplication::startDragDistance())
            {
                m_dragging = true;
                if (auto b = qobject_cast<QAbstractButton*>(obj)) b->setDown(false);
                if (begin) begin(m->globalPos());
            }
            if (m_dragging)
            {
                if (move) move(m->globalPos());
                return true;
            }
            break;
        }
        case QEvent::MouseButtonRelease:
            if (m_dragging)
            {
                const QPoint g = static_cast<QMouseEvent*>(e)->globalPos();
                m_dragging = false;
                m_down = false;
                if (end) end(g);
                return true;
            }
            m_down = false;
            break;
        default:
            break;
        }
        return QObject::eventFilter(obj, e);
    }
private:
    QPoint m_press;
    bool m_down = false, m_dragging = false;
};

class SceneTree : public QTreeWidget
{
public:
    SceneTree()
    {
        setDragEnabled(false);
        setAcceptDrops(false);
        setExpandsOnDoubleClick(false);                 // (a double click renames a variable)
    }

    // a drag starts from this row: the panel says whether it can, and what the label shows
    std::function<bool(QTreeWidgetItem*, QString*, QIcon*, bool, bool)> beginDrag;      // (Ctrl was down; the row was selected)
    // can the dragged models be dropped here (bool: as a copy); when not, the reason goes in the string (it is shown at the mouse)
    std::function<bool(QTreeWidgetItem*, int, bool, QString*)> accepts;
    std::function<bool(QTreeWidgetItem*)> takesOn;           // can a drop be ON this row (else above or below it only)
    std::function<void(QTreeWidgetItem*, int, QPoint, bool)> dropped;
    std::function<void()> dragEnded;
    std::function<bool()> alwaysCopy;                        // is what is carried only ever copied (a locked model is read-only: a reference)
    std::function<void(bool)> held;                          // the left button is down on the tree / is up again
    // the gap above a row is where a section can be started: may it be here (the row is a statement of the script or a section, not one of its arguments)
    std::function<bool(QTreeWidgetItem*)> gapAbove;
    std::function<void(QTreeWidgetItem*)> gapClicked;        // a click on the lit gap above this row
    // the gap after the last row (the end of the tree) is a place for a section too
    std::function<bool()> gapAtEnd;
    std::function<void()> gapEndClicked;
    // the INSERTION POINT: a press on the line of a gap (not on its circle) puts the point there -- above this row, or at the end of the tree --, and the point is drawn: the row it is above
    // (`end`: the end of the tree) and whether it was set (drawn faint while it is only the default, the end of the script)
    std::function<void(QTreeWidgetItem*)> gapPlaced;
    std::function<void()> gapEndPlaced;
    std::function<void(QTreeWidgetItem*, bool)> eyeCrossed;
    std::function<void(const QStringList&, const QList<bool>&)> eyesDragged;
    std::function<QTreeWidgetItem*(bool* end, bool* active)> markRow;
    // the hovered row whose model has properties (a result: its fields and numbers): the panel shows its tab for it; the row that is hovered
    // changes (null: none)
    std::function<bool(QTreeWidgetItem*)> hasProperties;
    std::function<void(QTreeWidgetItem*)> propertyRowChanged;

    bool dragging() const { return m_dragging; }
    int endGapY() const { return lastRowBottom(); }         // (where the gap after the last row is: the bottom of the last row that is shown)
    bool isEditing() const { return state() == EditingState; }
    QTreeWidgetItem* rowOf(const QModelIndex& index) const { return itemFromIndex(index); }
    // (the rows are made again when the scene changes: a row that was pressed or is hovered is gone with them)
    void resetDrop() { m_ok = false; m_over = nullptr; m_gap = nullptr; m_gapEnd = false; m_gapHot = false; m_propRow = nullptr; m_pressRow = nullptr; m_toggleRow = nullptr; m_replay.reset(); viewport()->update(); }

    void beginExternalDrag(const QString& text, const QIcon& icon, const QPoint& global)
    {
        m_ghost = text;
        m_ghostIcon = icon;
        m_pressRow = nullptr;
        m_toggleRow = nullptr;
        m_replay.reset();
        m_dragging = true;
        m_copy = false;
        viewport()->setCursor(Qt::ClosedHandCursor);
        qApp->installEventFilter(this);
        m_timer = startTimer(30);
        updateDrag(viewport()->mapFromGlobal(global));
    }
    void moveExternalDrag(const QPoint& global)
    {
        if (!m_dragging) return;
        m_copy = false;
        updateDrag(viewport()->mapFromGlobal(global));
    }
    void endExternalDrag(const QPoint& global, bool drop)
    {
        if (!m_dragging) return;
        QTreeWidgetItem* over = nullptr;
        const QPoint p = viewport()->mapFromGlobal(global);
        const bool inside = viewport()->rect().contains(p);
        const int at = where(p, &over);
        const bool ok = drop && inside && (!accepts || accepts(over, at, false, nullptr));
        endDrag();
        if (ok && dropped) dropped(over, at, global, false);
    }

    int where(const QPoint& pos, QTreeWidgetItem** over) const
    {
        QTreeWidgetItem* row = itemAt(pos);
        *over = row;
        if (!row) return ScenePanel::DropViewport;
        const QRect r = visualItemRect(row);
        const double f = double(pos.y() - r.top()) / std::max(1, r.height());
        const QString rowType = row->data(COL_NAME, ROLE_TYPE).toString();
        if (rowType == "hole" || rowType == "bcgroup") return ScenePanel::DropOn;     // (a placeholder: a model goes on it, whole row)
        if (takesOn && takesOn(row)) return f < 0.28 ? ScenePanel::DropAbove : f > 0.72 ? ScenePanel::DropBelow : ScenePanel::DropOn;
        return f < 0.5 ? ScenePanel::DropAbove : ScenePanel::DropBelow;
    }

protected:
    bool viewportEvent(QEvent* e) override
    {
        if (e->type() == QEvent::Leave && (m_gap || m_gapEnd || m_propRow))
        {
            m_gap = nullptr;
            m_gapEnd = false;
            m_gapHot = false;
            const bool hadProperties = m_propRow != nullptr;
            m_propRow = nullptr;
            viewport()->unsetCursor();
            viewport()->update();
            if (hadProperties && propertyRowChanged) propertyRowChanged(nullptr);
        }
        return QTreeWidget::viewportEvent(e);
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        // A press on the circle that shows between two rows (a + in a circle, when the mouse is in the gap) starts a section there; a press anywhere else in the gap is
        // a press on a row, as it always was
        if (e->button() == Qt::LeftButton && !(e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) && gapClicked && !m_dragging)
        {
            updateGap(e->pos());
            if (m_gapEnd && m_gapHot)
            {
                m_gapEnd = false;
                m_gapHot = false;
                viewport()->unsetCursor();
                viewport()->update();
                e->accept();
                if (gapEndClicked) gapEndClicked();
                return;
            }
            if (m_gap && m_gapHot)
            {
                QTreeWidgetItem* below = m_gap;
                m_gap = nullptr;
                viewport()->unsetCursor();
                viewport()->update();
                e->accept();
                gapClicked(below);
                return;
            }
            // A press on the line of the gap itself, a few pixels each side of it and away from the circle, puts the insertion point there (the rest of the row is the row's)
            if (m_gapEnd && gapEndPlaced && std::abs(e->pos().y() - lastRowBottom()) <= 3)
            {
                e->accept();
                gapEndPlaced();
                viewport()->update();
                return;
            }
            if (m_gap && gapPlaced && std::abs(e->pos().y() - visualItemRect(m_gap).top()) <= 3)
            {
                QTreeWidgetItem* below = m_gap;
                e->accept();
                gapPlaced(below);
                viewport()->update();
                return;
            }
        }
        m_pressRow = nullptr;
        m_toggleRow = nullptr;
        m_replay.reset();
        QTreeWidgetItem* hit = itemAt(e->pos());
        const bool wasSelected = hit && hit->isSelected();
        // Ctrl on a row: the press would change the selection (a Ctrl+click toggles the row) before a drag could begin -- a row that was selected would leave
        // it, and there would be nothing to carry; a row that was not would join the others, the models of the selection would be made ready to be dragged and
        // the tree made again under the hand, so that nothing was dragged at all.  The selection stays as it is until the button comes up: a drag carries THAT row
        // alone, as a reference (it becomes the selection then), and a click that was not a drag does what a Ctrl+click did
        if (e->button() == Qt::LeftButton && (e->modifiers() & Qt::ControlModifier) && !(e->modifiers() & Qt::ShiftModifier) &&
            hit && columnAt(e->pos().x()) == COL_NAME && (hit->flags() & Qt::ItemIsDragEnabled))
        {
            m_held = true;
            if (held) held(true);
            m_pressRow = hit;
            if (wasSelected) m_toggleRow = hit;                 // (a click takes it out of the selection)
            else m_replay.reset(new QMouseEvent(*e));           // (a click is given to Qt as it was: it joins the selection)
            m_pressPos = e->pos();
            m_pressCtrl = true;
            m_pressWasSelected = wasSelected;
            e->accept();
            return;
        }
        // A plain press on a row that is one of several selected: Qt would make it the only one selected at once (the tree does its own
        // drag, so Qt does not expect one), and the drag would carry that row alone.  The selection stays until the button comes up: a
        // drag carries all of it, and a click that was not a drag selects the row as it always did (Qt is given the press then)
        if (e->button() == Qt::LeftButton && !(e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) &&
            hit && wasSelected && columnAt(e->pos().x()) == COL_NAME && (hit->flags() & Qt::ItemIsDragEnabled) &&
            selectedItems().size() > 1)
        {
            m_held = true;
            if (held) held(true);
            m_pressRow = hit;
            m_replay.reset(new QMouseEvent(*e));
            m_pressPos = e->pos();
            m_pressCtrl = false;
            m_pressWasSelected = true;
            e->accept();
            return;
        }
        m_eyeDrag = false;
        m_eyeMoved = false;
        m_eyeKeys.clear();
        m_eyeShown.clear();
        m_eyeFirst.clear();
        m_eyeOverKey.clear();
        if (e->button() == Qt::LeftButton && !(e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) && hit && columnAt(e->pos().x()) == COL_EYE &&
            !hit->icon(COL_EYE).isNull() && eyesDragged)
        {
            const bool was = hit->data(COL_EYE, Qt::UserRole).toBool();
            m_eyeDrag = true;
            m_eyeKeys << hit->data(COL_NAME, ROLE_KEY).toString();
            m_eyeFirst << was;
            m_eyeShown << !was;
            m_eyeOverKey = m_eyeKeys.first();
            m_eyeLast = e->pos();
            m_eyePress = e->pos();
        }
        QTreeWidget::mousePressEvent(e);
        if (e->button() != Qt::LeftButton) return;
        m_held = true;
        if (held) held(true);
        QTreeWidgetItem* row = itemAt(e->pos());
        // (a press with Ctrl still toggles the selection, as a Ctrl+click does)
        if (row && columnAt(e->pos().x()) == COL_NAME && (row->flags() & Qt::ItemIsDragEnabled) &&
            !(e->modifiers() & Qt::ShiftModifier))
        {
            m_pressRow = row;
            m_pressPos = e->pos();
            m_pressCtrl = e->modifiers() & Qt::ControlModifier;
            m_pressWasSelected = wasSelected;
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!m_dragging && !(e->buttons() & Qt::LeftButton))
        {
            updateGap(e->pos());
            updateProp(e->pos());
        }
        if (m_eyeDrag && (e->buttons() & Qt::LeftButton))
        {
            const QPoint from = m_eyeLast, to = e->pos();
            m_eyeLast = to;
            const int steps = std::max(1, (std::abs(to.x() - from.x()) + std::abs(to.y() - from.y())) / 4);
            for (int s = 1; s <= steps; ++s)
            {
                const QPoint p(from.x() + (to.x() - from.x()) * s / steps, from.y() + (to.y() - from.y()) * s / steps);
                QTreeWidgetItem* over = itemAt(p);
                if (over && (columnAt(p.x()) != COL_EYE || over->icon(COL_EYE).isNull())) over = nullptr;
                if (!over)
                {
                    if (m_eyeMoved) m_eyeOverKey.clear();       // (off the eyes: coming back over one is an entering again; before any other eye was entered, a slip off the eye of the press is no entering)
                    continue;
                }
                const QString overKey = over->data(COL_NAME, ROLE_KEY).toString();
                if (overKey == m_eyeOverKey) continue;
                m_eyeOverKey = overKey;
                if (!m_eyeMoved)
                {
                    m_eyeMoved = true;
                    // (the eye the press was on shows what the press gave it: the row is found again at the place of the press, the tree may have been built anew since)
                    QTreeWidgetItem* pressed = itemAt(m_eyePress);
                    if (eyeCrossed && pressed && pressed->data(COL_NAME, ROLE_KEY).toString() == m_eyeKeys.first()) eyeCrossed(pressed, m_eyeShown.first());
                }
                int at = m_eyeKeys.indexOf(overKey);
                if (at < 0)
                {
                    m_eyeKeys << overKey;
                    const bool was = over->data(COL_EYE, Qt::UserRole).toBool();
                    m_eyeFirst << was;
                    m_eyeShown << !was;
                    at = int(m_eyeKeys.size()) - 1;
                }
                else m_eyeShown[at] = !m_eyeShown[at];
                if (eyeCrossed) eyeCrossed(over, m_eyeShown[at]);
            }
            if (m_eyeMoved)
            {
                e->accept();
                return;
            }
        }
        if (m_dragging)
        {
            m_copy = copyFor(e->modifiers());
            updateDrag(e->pos());
            e->accept();
            return;
        }
        // A press that was held back (on one of several selected rows) is not Qt's: a move it gets would start a rubber band from a
        // press it never saw, and the rubber band selects the row under the mouse alone -- the rest of the selection goes at the first
        // tremor of the hand.  Until the button comes up, or the drag begins, the moves are the tree's own
        const bool heldBack = bool(m_replay) || m_toggleRow;
        if (m_pressRow && (e->buttons() & Qt::LeftButton) &&
            (e->pos() - m_pressPos).manhattanLength() >= QApplication::startDragDistance())
        {
            QTreeWidgetItem* row = m_pressRow;
            m_pressRow = nullptr;
            m_toggleRow = nullptr;                      // (it is a drag, not a click: the selection stays)
            if (beginDrag && beginDrag(row, &m_ghost, &m_ghostIcon, m_pressCtrl, m_pressWasSelected))
            {
                m_replay.reset();                       // (a drag: the press that was held back is not given to Qt)
                m_dragging = true;
                m_copy = copyFor(e->modifiers());
                viewport()->setCursor(Qt::ClosedHandCursor);
                qApp->installEventFilter(this);
                m_timer = startTimer(30);
                updateDrag(e->pos());
                e->accept();
                return;
            }
        }
        if (heldBack && (e->buttons() & Qt::LeftButton))
        {
            e->accept();
            return;
        }
        QTreeWidget::mouseMoveEvent(e);
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        // A second click on the arrow in front of a row, quickly after the first, is a double click -- and Qt ignores a double click on the arrow (it
        // is not on the row), so the row did not open or close again: it felt like the arrow did not react.  The arrow's second click does what
        // the first did
        if (e->button() == Qt::LeftButton && !isEditing() && !m_dragging)
        {
            if (QTreeWidgetItem* row = itemAt(e->pos()))
            {
                const QRect r = visualItemRect(row);
                if (row->childCount() > 0 && e->pos().x() < r.left() && e->pos().x() >= r.left() - indentation())
                {
                    row->setExpanded(!row->isExpanded());
                    e->accept();
                    return;
                }
            }
        }
        QTreeWidget::mouseDoubleClickEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        const bool left = e->button() == Qt::LeftButton;
        if (left && m_eyeDrag)
        {
            const bool moved = m_eyeMoved;
            const QStringList keys = m_eyeKeys;
            const QList<bool> shown = m_eyeShown, first = m_eyeFirst;
            m_eyeDrag = false;
            m_eyeMoved = false;
            m_eyeKeys.clear();
            m_eyeShown.clear();
            m_eyeFirst.clear();
            m_eyeOverKey.clear();
            if (moved)
            {
                const bool wasBlocked = blockSignals(true);
                QTreeWidget::mouseReleaseEvent(e);
                blockSignals(wasBlocked);
                m_pressRow = nullptr;
                m_toggleRow = nullptr;
                if (m_held)
                {
                    m_held = false;
                    if (held) held(false);
                }
                // (only the rows whose eye ended in another state than it began in are edited: an eye that the pointer entered twice is back where it was)
                QStringList changed;
                QList<bool> states;
                for (int i = 0; i < keys.size(); ++i)
                    if (shown.value(i) != first.value(i))
                    {
                        changed << keys[i];
                        states << shown[i];
                    }
                if (eyesDragged && !changed.isEmpty()) eyesDragged(changed, states);
                return;
            }
        }
        if (m_dragging && left)
        {
            QTreeWidgetItem* over = nullptr;
            const int at = where(e->pos(), &over);
            const bool copy = copyFor(e->modifiers());
            const bool ok = !accepts || accepts(over, at, copy, nullptr);
            endDrag();
            e->accept();
            if (ok && dropped) dropped(over, at, e->globalPos(), copy);
        }
        else if (m_replay && left)
        {
            // (a click on one of several selected rows that did not become a drag: Qt is given the press that was held back, so the row
            // becomes the selection now, as a click always did)
            const std::unique_ptr<QMouseEvent> press = std::move(m_replay);
            if (itemAt(e->pos()) == itemAt(press->pos())) QTreeWidget::mousePressEvent(press.get());
            QTreeWidget::mouseReleaseEvent(e);
        }
        else if (m_toggleRow && left)
        {
            // (a Ctrl+click on a selected row that did not become a drag: the row leaves the selection)
            QTreeWidgetItem* row = m_toggleRow;
            m_toggleRow = nullptr;
            if (row && itemAt(e->pos()) == row)
                selectionModel()->select(indexFromItem(row), QItemSelectionModel::Toggle | QItemSelectionModel::Rows);
            e->accept();
        }
        else
        {
            QTreeWidget::mouseReleaseEvent(e);
        }
        if (left)
        {
            m_pressRow = nullptr;
            m_toggleRow = nullptr;
            if (m_held)
            {
                m_held = false;
                if (held) held(false);
            }
        }
    }
    bool eventFilter(QObject* obj, QEvent* e) override
    {
        // (Escape gives the drag up; Ctrl makes it a copy, as long as it is held)
        if (m_dragging && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape)
        {
            endDrag();
            return true;
        }
        if (m_dragging && (e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) &&
            static_cast<QKeyEvent*>(e)->key() == Qt::Key_Control)
        {
            m_copy = e->type() == QEvent::KeyPress || (alwaysCopy && alwaysCopy());
            updateDrag(m_pos);
        }
        return QTreeWidget::eventFilter(obj, e);
    }
    void timerEvent(QTimerEvent* e) override
    {
        if (e->timerId() != m_timer) { QTreeWidget::timerEvent(e); return; }
        // (near the top or the bottom edge the rows scroll, and the drop is looked at again)
        if (auto bar = verticalScrollBar())
        {
            const int y = m_pos.y();
            const int before = bar->value();
            if (y < 16) bar->setValue(before - 8);
            else if (y > viewport()->height() - 16) bar->setValue(before + 8);
            if (bar->value() != before) updateDrag(m_pos);
        }
    }
    void paintEvent(QPaintEvent* e) override
    {
        QTreeWidget::paintEvent(e);
        // (the insertion point first and the gap's own marks over it: the plus is on the top layer)
        if (!m_dragging) paintMark();
        if ((m_gap || m_gapEnd) && !m_dragging) paintGap();
        if (!m_dragging) return;
        QPainter p(viewport());
        p.setRenderHint(QPainter::Antialiasing);
        const QColor blue = m_copy ? kCopy : QColor(0x26, 0x8b, 0xd2);
        if (m_ok)
        {
            if (m_over && m_at == ScenePanel::DropOn)
            {
                QRect r = visualItemRect(m_over);
                r = QRect(1, r.top(), viewport()->width() - 2, r.height());
                p.setPen(QPen(blue, 1.6));
                p.setBrush(QColor(blue.red(), blue.green(), blue.blue(), 70));
                p.drawRoundedRect(r, 3, 3);
            }
            else
            {
                int y = 0;
                if (m_over)
                {
                    const QRect r = visualItemRect(m_over);
                    y = m_at == ScenePanel::DropAbove ? r.top() : r.bottom();
                }
                else
                {
                    // (the empty space: after the last row that is shown)
                    for (QTreeWidgetItemIterator i(this); *i; ++i)
                    {
                        const QRect r = visualItemRect(*i);
                        if (r.height() > 0) y = std::max(y, r.bottom());
                    }
                }
                p.setPen(QPen(blue, 2.0, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(4, y), QPointF(viewport()->width() - 4, y));
                p.setBrush(blue);
                p.drawEllipse(QPointF(4, y), 2.6, 2.6);
            }
        }
        // the dragged models, carried by the mouse (dim when they cannot be dropped where the mouse is)
        QFont f = font();
        f.setBold(true);
        p.setFont(f);
        const QFontMetrics fm(f);
        const QString shown = (m_copy ? QString("+ ") : QString()) + m_ghost;
        const int w = fm.horizontalAdvance(shown) + 34;
        const QRect box(m_pos + QPoint(14, 8), QSize(std::min(w, viewport()->width() - 8), 22));
        QRect fit = box;
        if (fit.right() > viewport()->width() - 2) fit.moveRight(viewport()->width() - 2);
        p.setOpacity(m_ok ? 0.96 : 0.6);
        p.setPen(QPen(m_ok ? blue : QColor(0xdc, 0x32, 0x2f), 1.4));
        p.setBrush(QColor(0x0b, 0x32, 0x40));
        p.drawRoundedRect(fit, 5, 5);
        m_ghostIcon.paint(&p, QRect(fit.left() + 4, fit.top() + 3, 16, 16));
        p.setPen(QColor(0xee, 0xe8, 0xd5));
        p.drawText(QRect(fit.left() + 24, fit.top(), fit.width() - 28, fit.height()), Qt::AlignVCenter | Qt::AlignLeft,
                   fm.elidedText(shown, Qt::ElideRight, fit.width() - 30));
        if (!m_ok && !m_why.isEmpty())
        {
            // why the drop is refused, in words, where the mouse is (the forbidden cursor alone does not say)
            QFont small = font();
            small.setPointSizeF(std::max(7.5, small.pointSizeF() * 0.95));
            p.setFont(small);
            const int width = std::max(120, viewport()->width() - 16);
            const QRect text = QFontMetrics(small).boundingRect(QRect(0, 0, width - 12, 1000), Qt::TextWordWrap, m_why);
            QRect note(8, fit.bottom() + 5, width, text.height() + 10);
            if (note.bottom() > viewport()->height() - 2) note.moveBottom(fit.top() - 5);
            if (note.top() < 2) note.moveTop(2);
            p.setOpacity(0.97);
            p.setPen(QPen(QColor(0xdc, 0x32, 0x2f), 1.2));
            p.setBrush(QColor(0x0b, 0x32, 0x40));
            p.drawRoundedRect(note, 5, 5);
            p.setPen(QColor(0xee, 0xe8, 0xd5));
            p.drawText(note.adjusted(6, 5, -6, -5), Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, m_why);
        }
    }

private:
    // The gap between two statements of the script (or sections): when the mouse is in it, a small circle with a plus shows in the middle of the tree, between the rows; a click
    // on the circle (not in the gap beside it) starts a new section there.  Hovering shows the option, and clicking a place of its own does it: a click between two rows
    // that was meant for a row does not make a section
    QRect gapCircleFor(QTreeWidgetItem* gap) const
    {
        const int radius = 9;
        const int y = gap ? visualItemRect(gap).top() : lastRowBottom();        // (no row: the gap at the end of the tree, below the last row that is shown)
        return QRect(viewport()->width() / 2 - radius, y - radius, 2 * radius, 2 * radius);
    }
    // The last row that is shown (an empty rectangle when there are none)
    QRect lastRowRect() const
    {
        QRect out;
        for (QTreeWidgetItemIterator i(const_cast<SceneTree*>(this)); *i; ++i)
        {
            const QRect r = visualItemRect(*i);
            if (r.height() > 0 && (out.isNull() || r.bottom() > out.bottom())) out = r;
        }
        return out;
    }
    // The bottom of it (0 when there are no rows)
    int lastRowBottom() const
    {
        const QRect r = lastRowRect();
        return r.isNull() ? 0 : r.bottom() + 1;
    }
    void updateGap(const QPoint& pos)
    {
        QTreeWidgetItem* gap = nullptr;
        bool end = false, hot = false;
        // (the mouse on the circle of a gap that is showing keeps it showing: the circle reaches over the rows on both sides of the gap)
        if (m_gap && gapCircleFor(m_gap).contains(pos))
        {
            gap = m_gap;
            hot = true;
        }
        else if (m_gapEnd && gapCircleFor(nullptr).contains(pos))
        {
            end = true;
            hot = true;
        }
        else if (gapAbove && !isEditing() && columnAt(pos.x()) == COL_NAME)
        {
            const QRect last = lastRowRect();
            if (QTreeWidgetItem* row = itemAt(pos))
            {
                const QRect r = visualItemRect(row);
                const int edge = std::max(6, r.height() / 3);
                if (pos.y() - r.top() <= edge) gap = row;                       // (the gap above this row)
                else if (r.bottom() - pos.y() <= edge) gap = itemBelow(row);     // (the gap below it, above the next row that is shown)
            }
            if (gap && !gapAbove(gap)) gap = nullptr;
            // (after the last row: the bottom edge of it, and the empty space under it -- the gap at the end of the tree)
            if (!gap && gapAtEnd && !last.isNull() && pos.y() <= last.bottom() + 22 && pos.y() >= last.bottom() - std::max(6, last.height() / 3))
                end = gapAtEnd();
            if (gap && gapCircleFor(gap).contains(pos)) hot = true;
            if (end && gapCircleFor(nullptr).contains(pos)) hot = true;
        }
        // (the mouse on the line of the gap, not on its circle: a press there puts the insertion point -- the band the press uses)
        bool line = false;
        if (!hot && (gap || end))
        {
            const int gapY = end ? lastRowBottom() : visualItemRect(gap).top();
            line = std::abs(pos.y() - gapY) <= 3;
        }
        if (gap == m_gap && end == m_gapEnd && hot == m_gapHot && line == m_gapLine) return;
        m_gap = gap;
        m_gapEnd = end;
        m_gapHot = hot;
        m_gapLine = line;
        if (hot || line) viewport()->setCursor(Qt::PointingHandCursor);
        else viewport()->unsetCursor();
        viewport()->update();
    }
    // The insertion point: a line along the gap it is on, with a small arrow at the left end -- what is added from the tree is written there.  Solid when it was set (a click on a gap,
    // the text cursor of the editor), faint while it is only the default: the end of the script
    void paintMark()
    {
        if (!markRow) return;
        bool end = true, active = false;
        QTreeWidgetItem* row = markRow(&end, &active);
        int y = 0;
        if (end)
        {
            y = lastRowBottom();
            if (y <= 0) return;
        }
        else
        {
            if (!row) return;
            const QRect r = visualItemRect(row);
            if (r.height() <= 0) return;                        // (a row that is not shown: inside a section that is closed)
            y = r.top();
        }
        QPainter p(viewport());
        p.setRenderHint(QPainter::Antialiasing);
        const QColor cyan(0x2a, 0xa1, 0x98);
        const int alpha = active ? 235 : 80;
        p.setPen(QPen(QColor(cyan.red(), cyan.green(), cyan.blue(), alpha), active ? 2.0 : 1.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(10, y), QPointF(viewport()->width() - 6, y));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(cyan.red(), cyan.green(), cyan.blue(), alpha));
        QPolygonF arrow;
        arrow << QPointF(2, y - 4) << QPointF(9, y) << QPointF(2, y + 4);
        p.drawPolygon(arrow);
    }
    void paintGap()
    {
        QPainter p(viewport());
        p.setRenderHint(QPainter::Antialiasing);
        const QColor blue(0x26, 0x8b, 0xd2);
        const QRect c = gapCircleFor(m_gapEnd ? nullptr : m_gap);
        // (a faint line along the gap, so that it is clear which gap the circle is for -- and a WHITE one while the mouse is on the line itself, where a press puts the insertion point:
        // it says that the place can be clicked)
        const int y = c.center().y();
        if (m_gapLine && !m_gapHot)
        {
            p.setPen(QPen(QColor(255, 255, 255, 245), 2.4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(6, y), QPointF(viewport()->width() - 6, y));
        }
        else
        {
            p.setPen(QPen(QColor(blue.red(), blue.green(), blue.blue(), 90), 1.2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(6, y), QPointF(viewport()->width() - 6, y));
        }
        p.setPen(QPen(blue, m_gapHot ? 2.0 : 1.6));
        p.setBrush(m_gapHot ? blue : QColor(0x0b, 0x32, 0x40));
        p.drawEllipse(QRectF(c).adjusted(1, 1, -1, -1));
        p.setPen(QPen(m_gapHot ? QColor(0xee, 0xe8, 0xd5) : blue, 2.0, Qt::SolidLine, Qt::RoundCap));
        const QPointF m = QRectF(c).center();
        p.drawLine(QPointF(m.x() - 4, m.y()), QPointF(m.x() + 4, m.y()));
        p.drawLine(QPointF(m.x(), m.y() - 4), QPointF(m.x(), m.y() + 4));
    }
    bool m_gapHot = false;                  // (the mouse is on the circle of the gap that shows)
    bool m_gapLine = false;                 // (the mouse is on the line of the gap that shows, a few pixels each side: a press puts the insertion point there)
    bool m_gapEnd = false;                  // (the gap that shows is the one at the end of the tree: after the last row)
    QTreeWidgetItem* m_gap = nullptr;       // (the row the lit gap is above)
    QTreeWidgetItem* m_propRow = nullptr;   // (the hovered row that has properties: its arrow is drawn)
    void updateProp(const QPoint& pos)
    {
        QTreeWidgetItem* row = nullptr;
        if (hasProperties && !isEditing())
        {
            row = itemAt(pos);
            if (row && !hasProperties(row)) row = nullptr;
        }
        if (row == m_propRow) return;
        m_propRow = row;
        viewport()->update();
        if (propertyRowChanged) propertyRowChanged(row);
    }

    // (Ctrl makes a drag a copy; so does what is carried when it can only be copied)
    bool copyFor(Qt::KeyboardModifiers mods) const { return (mods & Qt::ControlModifier) || (alwaysCopy && alwaysCopy()); }
    void updateDrag(const QPoint& pos)
    {
        m_pos = pos;
        QTreeWidgetItem* over = nullptr;
        const int at = where(pos, &over);
        m_why.clear();
        m_ok = !accepts || accepts(over, at, m_copy, &m_why);
        m_over = m_ok ? over : nullptr;
        m_at = at;
        viewport()->setCursor(m_ok ? Qt::ClosedHandCursor : Qt::ForbiddenCursor);
        viewport()->update();
    }
    void endDrag()
    {
        m_dragging = false;
        m_copy = false;
        qApp->removeEventFilter(this);
        if (m_timer) { killTimer(m_timer); m_timer = 0; }
        viewport()->unsetCursor();
        resetDrop();
        if (dragEnded) dragEnded();
    }

    QTreeWidgetItem* m_pressRow = nullptr;
    QTreeWidgetItem* m_toggleRow = nullptr;
    std::unique_ptr<QMouseEvent> m_replay;      // (a plain press on one of several selected rows, held back until the button comes up)
    QString m_why;                 // (why the models cannot be dropped where the mouse is)
    QPoint m_pressPos, m_pos;
    bool m_held = false, m_dragging = false;
    bool m_eyeDrag = false, m_eyeMoved = false;
    QList<bool> m_eyeShown, m_eyeFirst;
    QString m_eyeOverKey;                                                       // (the key of the row whose eye the pointer is on, empty when it is on none: a key, never the row, which is gone when the tree is built anew)
    QPoint m_eyeLast, m_eyePress;                                               // (where the pointer was at the last move: the rows that a quick move jumps over are found along the line; and where the press was)
    QStringList m_eyeKeys;
    bool m_copy = false, m_pressCtrl = false, m_pressWasSelected = false;
    int m_timer = 0;
    QString m_ghost;
    QIcon m_ghostIcon;
    QTreeWidgetItem* m_over = nullptr;
    int m_at = ScenePanel::DropViewport;
    bool m_ok = false;
};

}   // anonymous namespace

////////////////////////////////////////////////////////////////////////////////

namespace {

// The tab that opens the drawer of a model's properties: a small tab that sticks out of the right edge of the panel
class PropertyTab : public QWidget
{
public:
    explicit PropertyTab(QWidget* parent) : QWidget(parent)
    {
        setObjectName("PropertyTab");
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        hide();
    }
    std::function<void()> clicked, entered, left;
    bool active = false;                        // (its drawer is open)
protected:
    void enterEvent(QEvent*) override { m_hover = true; if (entered) entered(); update(); }
    void leaveEvent(QEvent*) override { m_hover = false; if (left) left(); update(); }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton) return;
        e->accept();
        if (clicked) clicked();
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool lit = m_hover || active;
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        // (square where it meets the panel, round on the outside)
        QPainterPath tab;
        tab.moveTo(r.left(), r.top());
        tab.lineTo(r.right() - 8, r.top());
        tab.quadTo(r.right(), r.top(), r.right(), r.top() + 8);
        tab.lineTo(r.right(), r.bottom() - 8);
        tab.quadTo(r.right(), r.bottom(), r.right() - 8, r.bottom());
        tab.lineTo(r.left(), r.bottom());
        p.fillPath(tab, lit ? QColor(0x2a, 0xa1, 0x98) : QColor(0x16, 0x4c, 0x5e, 248));
        p.setPen(QPen(lit ? QColor(0x4a, 0xc4, 0xb8) : QColor(0x2a, 0xa1, 0x98, 200), 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawPath(tab);
        const QPointF c = r.center() + QPointF(-0.5, 0);
        p.setPen(QPen(lit ? QColor(0x06, 0x26, 0x30) : QColor(0xee, 0xe8, 0xd5), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPolygonF chevron;
        chevron << QPointF(c.x() - 2.4, c.y() - 4.8) << QPointF(c.x() + 2.6, c.y()) << QPointF(c.x() - 2.4, c.y() + 4.8);
        p.drawPolyline(chevron);
    }
private:
    bool m_hover = false;
};

}   // anonymous namespace

ScenePanel::ScenePanel(QWidget* parent)
    : QFrame(parent), m_tree(new SceneTree), m_header(new QToolButton),
      m_note(new QLabel)
{
    setObjectName("ScenePanel");
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(
        "#ScenePanel { background: rgba(22, 76, 94, 222);"
        "  border: 1px solid rgba(147, 161, 161, 90); border-radius: 6px; }"
        "QTreeWidget { background: transparent; color: #eee8d5; border: none;"
        "  outline: none; font-size: 8.5pt; }"
        "QTreeWidget::item { padding: 1px 0px; }"
        "QTreeWidget::item:hover { background: rgba(147, 161, 161, 40); }"
        "QTreeWidget::item:selected { background: rgba(38, 139, 210, 150); color: white; }"
        "QToolButton#SceneHeader { color: #eee8d5; border: none; font-weight: bold;"
        "  font-size: 9pt; padding: 3px 6px; text-align: left; }"
        "QLabel { color: #93a1a1; font-size: 8pt; padding: 0px 6px 4px 6px; }"
        // The script has an error: the card says so (a red frame, the header, the note under the rows)
        "#ScenePanel[error=\"true\"] { border: 2px solid rgba(255, 56, 56, 245); }"
        "QToolButton#SceneHeader[error=\"true\"] { color: #ff4a4a; }"
        "QLabel[error=\"true\"] { color: #ff4a4a; font-size: 8.5pt; font-weight: bold; }"
        // What has to be done to run the script (a placeholder): orange, not red -- red is for what is wrong
        "QLabel[waiting=\"true\"] { color: #f5a623; font-size: 8.5pt; }"
        // The scroll bars of the card: a thin pill that floats over nothing -- no track, no arrows
        "QScrollBar:vertical { background: transparent; width: 11px; margin: 2px 0px; border: none; }"
        "QScrollBar::handle:vertical { background: rgba(147, 161, 161, 105); border-radius: 4px; min-height: 28px;"
        "  margin: 0px 2px; }"
        "QScrollBar::handle:vertical:hover, QScrollBar::handle:vertical:pressed { background: rgba(147, 161, 161, 190); }"
        "QScrollBar:horizontal { background: transparent; height: 11px; margin: 0px 2px; border: none; }"
        "QScrollBar::handle:horizontal { background: rgba(147, 161, 161, 105); border-radius: 4px; min-width: 28px;"
        "  margin: 2px 0px; }"
        "QScrollBar::handle:horizontal:hover, QScrollBar::handle:horizontal:pressed { background: rgba(147, 161, 161, 190); }"
        "QScrollBar::add-line, QScrollBar::sub-line { width: 0px; height: 0px; background: none; border: none; }"
        "QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }");

    m_header->setObjectName("SceneHeader");
    m_header->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_header->setText(headerText());
    m_header->setCursor(Qt::PointingHandCursor);
    m_header->setToolTip(T("Show / hide the model tree\nDrag a model onto an operation to make it one of its inputs,\n"
                         "or between two rows to move it in the script"));
    connect(m_header, &QToolButton::clicked, this, [this]{ setCollapsed(!m_collapsed); });

    m_tree->setColumnCount(9);
    m_tree->setHeaderHidden(true);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(COL_NAME, QHeaderView::Stretch);
    m_tree->header()->setMinimumSectionSize(16);
    m_tree->header()->setDefaultSectionSize(20);
    for (int c : {int(COL_EYE), int(COL_GIZMO), int(COL_LOCK), int(COL_CACHE), int(COL_ACTION), int(COL_RESET), int(COL_DELETE)})
    {
        m_tree->header()->setSectionResizeMode(c, QHeaderView::Fixed);
        m_tree->header()->resizeSection(c, 20);
    }
    // (the dot of a model whose surfaces cannot be pulled: narrow, and right after the name)
    m_tree->header()->setSectionResizeMode(COL_DOT, QHeaderView::Fixed);
    m_tree->header()->resizeSection(COL_DOT, 14);
    m_tree->header()->moveSection(m_tree->header()->visualIndex(COL_DOT), 1);
    m_tree->setIndentation(14);
    m_tree->setIconSize(QSize(16, 16));
    {   // Models are dragged by their rows with the mouse: onto an operation (an input of it), between rows (their place in the
        // script).  A double click on the name of a variable renames it
        auto tree = static_cast<SceneTree*>(m_tree);
        tree->beginDrag = [this](QTreeWidgetItem* row, QString* text, QIcon* icon, bool ctrl, bool wasSelected) {
            return beginDrag(row, text, icon, ctrl, wasSelected);
        };
        tree->accepts = [this](QTreeWidgetItem* over, int at, bool copy, QString* why) { return canDrop(over, at, copy, why); };
        tree->takesOn = [this](QTreeWidgetItem* row) {
            if (m_dragResultOn) return false;          // (an entry of a drawer goes above or below a statement, never into one)
            const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
            if (type == "hole" || type == "dep" || type == "bcgroup") return true;     // (a model goes on a placeholder, or takes the place of a shadow; the
                                                                                        // conditions row of a simulation takes what the simulation takes)
            if (type != "item") return false;
            const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
            const auto models = m_dragging ? m_dragModels : draggedModels();
            if (takesInput(it) || it["hole"].toBool() || (takesNumber(it) && allFields(models)) || (takesPoint(it) && allPoints(models))
                || regionDrop(it, models))
                return true;
            // (one of the models of a call can be replaced by a model of its kind dropped on it)
            if (!it.contains("owner") || models.isEmpty()) return false;
            for (const auto& m : models)
                if (!sameKind(m, it)) return false;
            return true;
        };
        tree->alwaysCopy = [this] {
            // A locked model is read-only: dragging it never moves it (its definition stays where it is), it makes a reference to it
            // wherever it is dropped.  (The shadow of a locked model is a reference already: it is moved like any other)
            if (!m_dragging || m_dragShadow) return false;
            for (const auto& m : m_dragModels)
                if (m.contains("locked")) return true;
            return false;
        };
        tree->dropped = [this](QTreeWidgetItem* over, int at, QPoint global, bool copy) { onDrop(over, at, global, copy); };
        tree->dragEnded = [this] { m_dragging = false; };            // (the models stay: the drop that follows needs them)
        tree->held = [this](bool down) { onTreeHeld(down); };
        tree->gapAbove = [this](QTreeWidgetItem* row) {
            if (m_dragging || m_textUnreadable || !m_source) return false;
            const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
            if (type != "item" && type != "section" && type != "python") return false;
            auto parent = row->parent();
            return !parent || parent->data(COL_NAME, ROLE_TYPE).toString() == "section";
        };
        tree->gapClicked = [this](QTreeWidgetItem* row) { createSectionBefore(row); };
        tree->gapAtEnd = [this] { return !m_dragging && !m_textUnreadable && m_source; };
        tree->gapEndClicked = [this] { createSectionAtEnd(); };
        tree->gapPlaced = [this](QTreeWidgetItem* row) { placeInsertion(gapKey(row), false); };
        tree->gapEndPlaced = [this] { placeInsertion(QString(), true); };
        tree->eyeCrossed = [](QTreeWidgetItem* r, bool show) {
            r->setData(COL_EYE, Qt::UserRole, show);
            r->setIcon(COL_EYE, eyeIcon(show));
            r->setToolTip(COL_EYE, show ? T("Hide") : T("Show"));
            if (show) r->setData(COL_NAME, Qt::ForegroundRole, QVariant());
            else r->setForeground(COL_NAME, kDim);
        };
        tree->eyesDragged = [this](const QStringList& keys, const QList<bool>& shows) {
            // (the drag holds the KEYS of its rows: the tree was built anew while the button was down, and the rows it crossed are gone; each row found again by its key gets the state that was meant for it)
            const QList<QTreeWidgetItem*> now = rowsOfKeys(keys);
            QList<bool> states;
            for (QTreeWidgetItem* r : now) states << shows.value(keys.indexOf(r->data(COL_NAME, ROLE_KEY).toString()), true);
            applyEyes(now, states);
        };
        tree->markRow = [this](bool* end, bool* active) { return insertionRow(end, active); };
        tree->hasProperties = [this](QTreeWidgetItem* row) {
            return row->data(COL_NAME, ROLE_TYPE).toString() == "item" &&
                   !row->data(COL_NAME, ROLE_ITEM).toJsonObject()["properties"].toArray().isEmpty() && !m_dragging;
        };
        tree->propertyRowChanged = [this](QTreeWidgetItem* row) {
            if (row) showPropertyTab(row);
            else m_propTabHide.start();
        };
        m_propTabHide.setSingleShot(true);
        m_propTabHide.setInterval(220);
        connect(&m_propTabHide, &QTimer::timeout, this, [this] {
            // (it stays while the mouse is on it, or the drawer it opened is there)
            if (m_propTab && (m_propTab->underMouse() || m_drawer)) return;
            hidePropertyTab();
        });
        connect(m_tree->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { hidePropertyTab(); });
        installEventFilter(this);               // (the tab follows the panel when it is moved, sized or hidden)

        auto renamer = new RenameDelegate;
        renamer->setParent(m_tree);
        // (the script is renamed as the name is typed; Enter or leaving the field keeps it, Escape gives the old name back, and a
        // name that is not one -- empty, taken, a keyword -- does not stay either: the script has the name it had before)
        renamer->typed = [this](const QModelIndex& index, const QString& text) {
            auto row = static_cast<SceneTree*>(m_tree)->rowOf(index);
            if (!row) return;
            if (row->data(COL_NAME, ROLE_TYPE).toString() == "section") liveRenameSection(row, text);
            else liveRename(row, text);
        };
        renamer->renamed = [this](const QModelIndex& index, const QString& text) {
            auto row = static_cast<SceneTree*>(m_tree)->rowOf(index);
            if (!row) return;
            if (m_revertClock.isValid() && m_revertClock.elapsed() < 500) return;       // (Escape was pressed: see m_revertClock)
            if (row->data(COL_NAME, ROLE_TYPE).toString() == "section")
            {
                // (the comment was written as the name was typed -- a name that was set some other way is written now; a name with nothing in
                // it is no name: the old one stays)
                const QString name = text.trimmed();
                if (m_sectionRename.active)
                {
                    const QString want = name.isEmpty() ? m_sectionRename.original : name;
                    if (want != m_sectionRename.current) liveRenameSection(row, want);
                }
                else if (!name.isEmpty() && name != row->data(COL_NAME, ROLE_RENAME).toString())
                {
                    liveRenameSection(row, name);
                }
                return;
            }
            // (what the script calls it now: after typing, the last name that could be one)
            const QString current = row->data(COL_NAME, ROLE_RENAME).toString();
            const bool had = m_renaming.active && m_renaming.current == current;
            const QString original = had ? m_renaming.original : current;
            if (!applyRename(current, text, false) && original != current) applyRename(current, original, true);
        };
        connect(renamer, &QAbstractItemDelegate::closeEditor, this, [this](QWidget*, QAbstractItemDelegate::EndEditHint hint) {
            if (m_sectionRename.active) { endSectionRename(hint != QAbstractItemDelegate::RevertModelCache); return; }
            endRenaming(hint != QAbstractItemDelegate::RevertModelCache);
        });
        m_tree->setItemDelegateForColumn(COL_NAME, renamer);
        for (int c : {int(COL_EYE), int(COL_GIZMO), int(COL_LOCK), int(COL_CACHE), int(COL_ACTION), int(COL_RESET), int(COL_DELETE), int(COL_DOT)})
        {
            auto none = new NoEditDelegate;
            none->setParent(m_tree);
            m_tree->setItemDelegateForColumn(c, none);
        }
        m_tree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    }
    m_tree->setMouseTracking(true);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setFocusPolicy(Qt::NoFocus);
    m_tree->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // Several rows can be selected, as in a file list: Ctrl+click adds one or takes it out, Shift+click selects
    // the rows from the one clicked before to this one (the modifiers of the click are noted by the event filter)
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->viewport()->installEventFilter(this);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &ScenePanel::onSelectionChanged);
    m_prepareTimer.setSingleShot(true);
    m_prepareTimer.setInterval(60);
    connect(&m_prepareTimer, &QTimer::timeout, this, &ScenePanel::prepareSelection);
    connect(m_tree, &QTreeWidget::itemClicked, this, &ScenePanel::onItemClicked);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, &ScenePanel::onItemDoubleClicked);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &ScenePanel::onContextMenu);
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* i){
        if (!m_rebuilding) noteExpansion(i, true);
        setCollapsed(m_collapsed);    // resize to the new row count
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* i){
        if (!m_rebuilding) noteExpansion(i, false);
        setCollapsed(m_collapsed);
    });
    // (what is collapsed is a property of the file: written a moment after it changed, and when the application ends)
    m_expandSaveTimer.setSingleShot(true);
    m_expandSaveTimer.setInterval(400);
    connect(&m_expandSaveTimer, &QTimer::timeout, this, &ScenePanel::saveExpandState);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &ScenePanel::saveExpandState);

    m_note->setWordWrap(true);
    m_note->setOpenExternalLinks(false);
    m_note->setTextInteractionFlags(Qt::TextBrowserInteraction);       // (an error or a note under the tree can be selected and copied; its links work as they did)
    {
        QPalette amber = m_note->palette();
        amber.setColor(QPalette::Link, QColor(0xf0, 0xa0, 0x40));
        amber.setColor(QPalette::LinkVisited, QColor(0xf0, 0xa0, 0x40));
        m_note->setPalette(amber);
    }
    connect(m_note, &QLabel::linkActivated, this, [this](const QString& link) {
        // (a placeholder of the script: "hole:line:column", 0-based)
        const QStringList p = link.split(':');
        if (p.size() == 3 && p[0] == "hole") emit(placeholderRequested(p[1].toInt(), p[2].toInt()));
    });
    m_note->hide();

    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 3, 6, 6);            // (the margin is where the card is resized from)
    layout->setSpacing(0);
    layout->addWidget(m_header);
    layout->addWidget(m_tree);
    layout->addWidget(m_note);

    // (not narrower than the names need: at 220 the columns of the buttons left a row about 20 pixels for its name, and the tour's Rename step showed none)
    setMinimumWidth(260);
    new CardController(this, "model-tree", m_header, QSize(260, 80));      // (dragged by its header, resized from its edges)
    m_tree->setTextElideMode(Qt::ElideMiddle);
    if (parent)
    {
        parent->installEventFilter(this);
    }
    move(8, 8);
    resize(320, 60);
}

bool ScenePanel::eventFilter(QObject* obj, QEvent* e)
{
    // (Escape in a field of the render settings gives up what was typed)
    if (auto field = qobject_cast<QLineEdit*>(obj))
    {
        if (field->property("fn").isValid() && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape)
        {
            field->setText(field->property("shown").toString());
            field->clearFocus();
            return true;
        }
    }
    if (obj == parentWidget() && e->type() == QEvent::Resize)
    {
        setCollapsed(m_collapsed);
    }
    if (obj == this && (e->type() == QEvent::Move || e->type() == QEvent::Resize))
    {
        if (m_propTab && m_propTab->isVisible()) placePropertyTab();
    }
    if (obj == this && e->type() == QEvent::Hide) hidePropertyTab();
    // (the panel pulled out into a window of its own, or put back: the gutter for the tab of the properties)
    if (obj == this && e->type() == QEvent::DynamicPropertyChange && static_cast<QDynamicPropertyChangeEvent*>(e)->propertyName() == "floating") applyPropertyGutter();
    // (the modifiers of a click on the tree: itemClicked, which comes after the release, does not carry them)
    if (obj == m_tree->viewport() && (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonRelease))
    {
        m_clickMods = static_cast<QMouseEvent*>(e)->modifiers();
    }
    if (obj == m_tree->viewport() && e->type() == QEvent::MouseButtonPress)
    {
        // (what was selected when the button went down: a click on a button of one of several selected rows is for all of them, but the
        // click makes that row the only one selected before itemClicked comes)
        m_pressedSelection.clear();
        for (auto row : m_tree->selectedItems()) m_pressedSelection << row->data(COL_NAME, ROLE_KEY).toString();
    }
    return QFrame::eventFilter(obj, e);
}

void ScenePanel::setCollapsed(bool c)
{
    m_collapsed = c;
    m_tree->setVisible(!c);
    m_note->setVisible(!c && !m_note->text().isEmpty());
    m_header->setText(headerText());
    if (CardController::sized(this))
    {
        // (a card the user sized keeps its size: only collapsing to the header and opening again change it)
        if (property("collapsedBefore").toBool() != c)
        {
            setProperty("collapsedBefore", c);
            CardController::collapse(this, c, m_header->sizeHint().height() + 14);
        }
        return;
    }
    adjustSize();
    resize(360, height());                  // (wide enough for "boundary conditions" under a simulation; the user can make it wider or narrower)
    if (parentWidget())
    {
        const int maxH = parentWidget()->height() * 0.62;
        int h = m_header->sizeHint().height() + 8;
        if (!c)
        {
            // Height from the visible rows
            int rows = 0;
            std::function<void(QTreeWidgetItem*)> count = [&](QTreeWidgetItem* i) {
                rows++;
                if (i->isExpanded())
                    for (int k=0; k < i->childCount(); ++k) count(i->child(k));
            };
            for (int k=0; k < m_tree->topLevelItemCount(); ++k) count(m_tree->topLevelItem(k));
            const int rowH = std::max(18, m_tree->sizeHintForRow(0));
            h += std::max(1, rows) * rowH + 6;
            if (m_note->isVisible()) h += m_note->sizeHint().height();
        }
        resize(width(), std::min(h, std::max(80, maxH)));
    }
}

void ScenePanel::setScene(const QString& json)
{
    static const bool sceneTiming = std::getenv("FIELDES_TIMING") != nullptr;
    QElapsedTimer sceneStage;
    sceneStage.start();
    const auto doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject())
    {
        return;
    }
    // (a text that does not parse -- a line that is being typed -- gives no tree: the rows stay as they were, and the editor says what
    // is wrong)
    m_textUnreadable = doc.object().contains("syntax_error");
    if (m_textUnreadable) return;
    if (staleWhileRenaming(doc.object())) return;
    // The tree that an edit of the rows made at once (a prediction) is not given back to the text before it by a run that was begun
    // before the edit and could not be stopped in time: the scene of the run that fits the script is on its way (every edit has one)
    if (m_predicted && m_source)
    {
        const QString md5 = doc.object()["source_md5"].toString();
        if (!md5.isEmpty() && md5 != md5Hex(m_source())) return;
    }
    if (sceneTiming) std::fprintf(stderr, "[scene] %lld characters, read and checked in %lld ms\n", static_cast<long long>(json.size()), static_cast<long long>(sceneStage.restart()));
    m_scene = doc.object();
    patchGizmoModes();
    if (sceneTiming) std::fprintf(stderr, "[scene] the gizmo modes were patched in %lld ms\n", static_cast<long long>(sceneStage.restart()));
    m_sceneClock.start();
    m_predicted = false;
    m_liveSettingStale = false;         // (the spans of the scene are those of a run again)
    // The models that have no row in the scene of a finished run are forgotten by prepareSelection's "tried once" for their handles: a model that is deleted and made again under the same name
    // (rectangle_1, extrude_1) is a new model, and gets its handles; it kept being taken for the old one, which had been tried, so the extrusion made the second time had no numbers for its ends
    if (m_scene["run_done"].toBool() && !m_scene["errored"].toBool() && !m_handlesTried.isEmpty())
    {
        QSet<QString> present;
        for (const auto v : m_scene["items"].toArray()) present << keyOf(v.toObject());
        for (auto it = m_handlesTried.begin(); it != m_handlesTried.end();)
        {
            if (present.contains(*it)) ++it; else it = m_handlesTried.erase(it);
        }
    }
    // The tree of this text is kept for the next time it is opened (a scene of a run of the text that is in the editor now)
    if (m_source && m_scene["run_done"].toBool() && !m_scene["errored"].toBool() && m_scene["source_md5"].toString() == md5Hex(m_source()))
        saveSceneCache(json, m_scene["source_md5"].toString());
    scheduleLostEdges();
    TypeIcons::setKinds(m_scene["kinds"].toObject());
    TypeIcons::setDomains(m_scene["domains"].toObject());
    if (sceneTiming) std::fprintf(stderr, "[scene] the bookkeeping, the md5 of the text and the saved copy took %lld ms\n", static_cast<long long>(sceneStage.restart()));
    ++m_generation;
    rebuild();
    if (sceneTiming) std::fprintf(stderr, "[scene] the rows were built in %lld ms\n", static_cast<long long>(sceneStage.restart()));
    // Expressions that were named for a multi-selection: the selection is the same models again, under their new names
    if (!m_reselect.isEmpty())
    {
        QList<QTreeWidgetItem*> rows;
        bool all = true;
        for (const QString& key : m_reselect)
        {
            QTreeWidgetItem* found = nullptr;
            for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
            {
                if ((*i)->data(COL_NAME, ROLE_KEY).toString() == key &&
                    (*i)->data(COL_NAME, ROLE_TYPE).toString() == "item") { found = *i; break; }
            }
            if (found) rows << found; else all = false;
        }
        if (all || ++m_reselectTries > 8)
        {
            m_reselect.clear();
            m_tree->clearSelection();
            for (auto r : rows) m_tree->setCurrentItem(r, 0, QItemSelectionModel::Select | QItemSelectionModel::Rows);
        }
    }
    // (a model locked or unlocked while it is in a selection of several: what the selection can do changes, said without a popup)
    noteLockedInMulti(false);
    // (the shapes of this run are in the viewport already, and a changed shape is a new one: the selected models are
    // lit up again, from the lines they are on now)
    lightSelected();
    updateActiveSymmetry();
    updateMultiNote();
    if (sceneTiming) std::fprintf(stderr, "[scene] the rest of setScene took %lld ms\n", static_cast<long long>(sceneStage.restart()));
    updateProvisional();
    updateFieldView();
    // A click that was refused because the rows were of an older text (refuseOutOfDate) says so again now that the rows are the script's
    if (!m_refusedNote.isEmpty() && m_source && m_scene["source_md5"].toString() == md5Hex(m_source()))
    {
        const QString note = m_refusedNote;
        m_refusedNote.clear();
        notify(note);
    }
    // The run that answers an edit of prepareSelection is done: the scene is current again, and a selection that
    // grew meanwhile gets its numbers too
    m_editPending = false;
    if (m_prepareAgain)
    {
        m_prepareAgain = false;
        m_prepareTimer.start();
    }
    else if (m_afterRun)
    {
        // (a menu entry chosen while the script was being edited: now the scene is current)
        const auto later = m_afterRun;
        m_afterRun = nullptr;
        QTimer::singleShot(0, this, later);
    }
    QTimer::singleShot(0, this, [this] { alignPathExtrudeProfiles(); });

    // A displayed expression was just given a name: its mode goes on once the variable exists
    if (!m_pending.var.isEmpty())
    {
        const QJsonObject target = itemForVar(m_pending.var);
        // (a copy of several: every one of them must exist before the copies are made)
        QList<QJsonObject> all{target};
        bool ready = !target.isEmpty();
        for (const QString& v : m_pending.together)
        {
            const QJsonObject t = itemForVar(v);
            if (t.isEmpty()) ready = false;
            else all << t;
        }
        if (ready)
        {
            const QString mode = m_pending.mode;
            m_pending = Pending();
            m_selectedKey = keyOf(target);          // (the new variable is the selected model now)
            m_selectOrder = QStringList{m_selectedKey};
            QTimer::singleShot(0, this, [=]{
                if (mode == "cache") toggleCache(target);
                else if (mode == "lock") toggleLock(target);
                else if (mode == "copy") duplicateModels(all);          // (Shift+D, Ctrl+D on expressions that had no name: they have one now)
                else if (mode == "link") linkModels(all);
                else setMode(target, mode);
            });
        }
        else if (++m_pending.tries > 8)
        {
            m_pending = Pending();
        }
    }

    // A model made from a viewport menu is selected once the script that makes it has run
    if (!m_selectNew.isEmpty())
    {
        if (selectVar(m_selectNew))
        {
            // (a duplicate of several models: the copies are the selection, all of them -- the old models are not)
            for (const QString& more : m_selectNewMore) selectVar(more, true);
            if (!m_selectNewMore.isEmpty()) lightSelected();
            m_selectNew.clear();
            m_selectNewMore.clear();
        }
        else if (++m_selectNewTries > 8)
        {
            m_selectNew.clear();
            m_selectNewMore.clear();
        }
    }

    // The argument of the placement that a click wrote is selected in the code, ready to be typed over
    if (!m_selectArg.first.isEmpty())
    {
        const QJsonObject target = itemForVar(m_selectArg.first);
        bool done = false;
        for (const auto av : target["args"].toArray())
        {
            const QJsonObject a = av.toObject();
            if (a["param"].toString() != m_selectArg.second || a["default"].toBool()) continue;
            const auto span = a["select"].toArray().size() >= 4 ? a["select"].toArray() : a["span"].toArray();
            if (span.size() >= 4)
            {
                emit(spanRequested(span[0].toInt() - 1, span[1].toInt(), span[2].toInt() - 1, span[3].toInt()));
                done = true;
            }
        }
        if (done || ++m_selectArgTries > 8)
        {
            m_selectArg = QPair<QString, QString>();
            m_selectArgTries = 0;
        }
    }
    announceGizmoModes();

    // What is selected is made ready to be dragged after every run, not only after the runs that something asked it of (a model
    // shown by the isolate key, a script that was edited by hand): it writes nothing for a model that is ready
    if (!m_prepareAgain && !m_editPending && (!selectedModels().isEmpty() || !extrusionsToPrepare().isEmpty()) && !m_treeHeld) m_prepareTimer.start();

    // A model that reaches out of the render region: the region grows, in the script (only for the scene of a run that is of the text that is
    // in the editor, and that has run to its end)
    QTimer::singleShot(0, this, [this] { fitRegion(); });

    // A click made while the script was running again waits for this scene (one at a time: see runDeferred)
    runDeferred();
}

void ScenePanel::fitRegion()
{
    static const bool timing = std::getenv("FIELDES_TIMING") != nullptr;
    if (m_predicted || !m_source || m_scene["errored"].toBool() || !m_scene["run_done"].toBool() ||
        m_scene["source_md5"].toString() != md5Hex(m_source()))
    {
        if (timing)
            std::cerr << "[region] not fitted: predicted " << m_predicted << " errored " << m_scene["errored"].toBool() << " run_done "
                      << m_scene["run_done"].toBool() << " same text " << (m_source && m_scene["source_md5"].toString() == md5Hex(m_source())) << std::endl;
        return;
    }
    const auto settings = m_scene["settings"].toObject();
    const auto setBounds = settings["set_bounds"].toObject();
    // Auto scale off: the region is what the script says
    if (setBounds.contains("auto_scale") && !setBounds["auto_scale"].toBool(true)) return;
    auto sane = [](double v) { return std::isfinite(v) && std::abs(v) < 1e6; };
    // The box of the models that are shown and drawn (a point is not drawn, and neither is a field: they do not say how far the region reaches)
    double nlo[3], nhi[3];
    bool any = false;
    int unknown = 0;                // (bodies that are meshed in the region and whose extent is not known: the region cannot be said to hold them.
                                    // A profile or a line is drawn from its points, not meshed: the region has nothing to hold of it)
    auto drawnBody = [](const QString& t) { return t == "solid" || t == "lattice" || t == "import"; };
    bool hasReference = false;
    for (const auto v : m_scene["items"].toArray())
    {
        const auto it = v.toObject();
        if (it["callee"].toString() == QLatin1String("reference_image")) hasReference = true;
        if (!it["visible"].toBool() || it["failed"].toBool() || it["kind"].toString() == "failed") continue;
        if (it.contains("displayable") && !it["displayable"].toBool()) continue;
        const QString type = it["type"].toString();
        if (type == "point" || type == "points" || type == "field") continue;
        if (it["callee"].toString().endsWith("_surface") && it["bounds"].toArray().size() != 2)
        {
            ++unknown;
            continue;
        }
        const auto b = it["bounds"].toArray();
        if (b.size() != 2)
        {
            if (drawnBody(type)) ++unknown;
            if (timing) std::cerr << "[region] " << it["var"].toString().toStdString() << " (" << type.toStdString() << ") has no box" << std::endl;
            continue;
        }
        double l[3], h[3];
        bool ok = true;
        for (int k = 0; k < 3; ++k)
        {
            l[k] = b[0].toArray()[k].toDouble();
            h[k] = b[1].toArray()[k].toDouble();
            ok = ok && sane(l[k]) && sane(h[k]) && h[k] >= l[k];
        }
        if (timing)
            std::cerr << "[region] " << it["var"].toString().toStdString() << " (" << type.toStdString() << ") box (" << l[0] << ", " << l[1] << ", " << l[2] << ")-("
                      << h[0] << ", " << h[1] << ", " << h[2] << ")" << (ok ? "" : " (not usable)") << std::endl;
        if (!ok)
        {
            if (drawnBody(type)) ++unknown;
            continue;
        }
        for (int k = 0; k < 3; ++k)
        {
            nlo[k] = any ? std::min(nlo[k], l[k]) : l[k];
            nhi[k] = any ? std::max(nhi[k], h[k]) : h[k];
        }
        any = true;
    }
    if (!any) return;
    // The region now: the script's, else the default one
    double lo[3] = {-10, -10, -10}, hi[3] = {10, 10, 10};
    const auto set = settings["bounds"].toObject()["value"].toArray();
    if (set.size() == 2)
    {
        for (int k = 0; k < 3; ++k)
        {
            lo[k] = set[0].toArray()[k].toDouble();
            hi[k] = set[1].toArray()[k].toDouble();
        }
    }
    else if (settings.contains("set_bounds"))
    {
        // The script sets a region, but the run has not got to that line (it stopped before it): what the region is is not known, and the
        // default one is not what is in the script -- nothing is written on a guess
        return;
    }
    const bool allowShrink = (m_regionFitted || m_frameAfterFit) && unknown == 0 && !hasReference;
    m_regionFitted = true;
    bool outside = false;
    // (the default region, when the script sets none: a model that stands exactly on its faces -- a cube from -10 to 10 -- has no surface in it, the mesher finds no change of sign on the
    // edge of the region, and nothing is drawn.  One that reaches them is made room for like one that is past them)
    const bool defaultRegion = set.size() != 2;
    for (int k = 0; k < 3; ++k)
    {
        outside = outside || nlo[k] < lo[k] - 1e-6 || nhi[k] > hi[k] + 1e-6 || (defaultRegion && (nlo[k] < lo[k] + 1e-6 || nhi[k] > hi[k] - 1e-6));
    }
    if (timing)
        std::cerr << "[region] models (" << nlo[0] << ", " << nlo[1] << ", " << nlo[2] << ")-(" << nhi[0] << ", " << nhi[1] << ", " << nhi[2] << ") region ("
                  << lo[0] << ", " << lo[1] << ", " << lo[2] << ")-(" << hi[0] << ", " << hi[1] << ", " << hi[2] << ") outside " << outside << " may shrink "
                  << allowShrink << " unknown " << unknown << std::endl;
    // Room round the models: a tenth of their size, at least 1 mm
    const double boxLongest = std::max(nhi[0] - nlo[0], std::max(nhi[1] - nlo[1], nhi[2] - nlo[2]));
    const double room = std::max(1.0, 0.1 * boxLongest);
    // The region shrinks to them when it has become much larger than they need (models that got smaller or went away: with none left it is
    // not touched -- there is nothing to fit it to)
    const double regionLongest = std::max(hi[0] - lo[0], std::max(hi[1] - lo[1], hi[2] - lo[2]));
    const bool shrink = allowShrink && !outside && regionLongest > 2.5 * (boxLongest + 2 * room);
    if (!outside && !shrink)
    {
        m_frameAfterFit = false;        // (the region holds the models already: the camera was framed on the settings of this run)
        return;
    }
    // The region grown on the sides that are reached (or, shrinking, fitted to the models): whole numbers, with that room
    QStringList text;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (int k = 0; k < 3; ++k)
        {
            if (shrink) text << regionNumber(pass == 0 ? nlo[k] - room : nhi[k] + room, pass == 0 ? -1 : 1);
            else text << (pass == 0 ? regionNumber(nlo[k] < lo[k] + (defaultRegion ? 1e-6 : 0.0) ? nlo[k] - room : lo[k], -1)
                                    : regionNumber(nhi[k] > hi[k] - (defaultRegion ? 1e-6 : 0.0) ? nhi[k] + room : hi[k], 1));
        }
    }
    writeRegion(text, nlo, nhi, !m_frameAfterFit);
    if (m_frameAfterFit)
    {
        m_frameAfterFit = false;
        emit(frameRegionNext());
    }
}

// The call that sets the region, written with the six numbers `text` (a corner at a time: low x y z, high x y z); `nlo` / `nhi` the box of the models, which a region
// that is made of them (`*roi(...)`) is given as a box.  An edit of the script, like any other: it is made when it is not the same text
void ScenePanel::writeRegion(const QStringList& text, const double nlo[3], const double nhi[3], bool silent)
{
    const auto settings = m_scene["settings"].toObject();
    const auto setBounds = settings["set_bounds"].toObject();
    // (auto_scale is written out although it is the default: what the script does is in the script, not hidden in a default)
    const QString call = QString("view.set_bounds([%1, %2, %3], [%4, %5, %6], auto_scale=True)").arg(text[0], text[1], text[2], text[3], text[4], text[5]);
    if (!settings.contains("set_bounds") || !setBounds.contains("span"))
    {
        insertSettingLine(call, "set_bounds", true);
        return;
    }
    const auto span = setBounds["span"].toArray();
    const QString current = spanText(span);
    // (the other arguments of the call stay: auto_scale=..., and the region the script gets from the models, view.set_bounds(*roi(parts)), stays
    // that: the new models are given to roi as a box)
    static const QRegularExpression fromRoi(R"(^view\.set_bounds\(\s*\*\s*roi\((.*)\)(\s*,\s*auto_scale\s*=\s*\w+)?\s*\)$)",
                                            QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression autoArg(R"((\s*,\s*auto_scale\s*=\s*\w+)\s*\)$)");
    const auto m = fromRoi.match(current);
    const auto a = autoArg.match(current);
    // (the argument the call has stays as it is; one that has none is given auto_scale=True, which it was running with)
    const QString extra = a.hasMatch() ? a.captured(1) : QString(", auto_scale=True");
    QString replacement = call.left(call.size() - QString(", auto_scale=True)").size()) + extra + ")";
    if (m.hasMatch())
    {
        QStringList lowText, highText;
        for (int k = 0; k < 3; ++k)
        {
            lowText << regionNumber(nlo[k], -1);
            highText << regionNumber(nhi[k], 1);
        }
        replacement = "view.set_bounds(*roi(" + m.captured(1) + ", ((" + lowText.join(", ") + "), (" + highText.join(", ") + ")))" + extra + ")";
    }
    if (replacement == current) return;
    // (the same text written again within a moment would be a region that cannot hold the model: not a loop)
    if (replacement == m_lastRegionEdit && m_regionEditClock.isValid() && m_regionEditClock.elapsed() < 2000) return;
    m_lastRegionEdit = replacement;
    m_regionEditClock.start();
    const QList<TextEdit> edits{TextEdit{span[0].toInt() - 1, span[1].toInt(), span[2].toInt() - 1, span[3].toInt(), replacement}};
    if (!silent || m.hasMatch() || span[0].toInt() != span[2].toInt())          // (a region made of the models is worked out by the script, so it runs)
    {
        emit(editScriptLive(edits, "Grow the region"));
        return;
    }
    const QVector3D low(text[0].toFloat(), text[1].toFloat(), text[2].toFloat()), high(text[3].toFloat(), text[4].toFloat(), text[5].toFloat());
    editFollowed(edits, "Grow the region", [&](QJsonObject& scene, const QVector<int>&) {
        QJsonObject all = scene["settings"].toObject();
        QJsonObject bounds = all["bounds"].toObject();
        bounds["value"] = QJsonArray{QJsonArray{low.x(), low.y(), low.z()}, QJsonArray{high.x(), high.y(), high.z()}};
        all["bounds"] = bounds;
        QJsonObject line = all["set_bounds"].toObject();
        QJsonArray at = line["span"].toArray();
        at[3] = at[1].toInt() + int(replacement.size());
        line["span"] = at;
        all["set_bounds"] = line;
        scene["settings"] = all;
    }, true);
    emit(regionFitted(low, high));
}

// The region a drag has grown to (the viewport made it live, so that the model that is dragged out of it is never cut off: see View::growRegionForPreview) is written into
// the script at once, with the numbers of the drag: the run that follows has it, and there is no picture of a model that is cut off, nor a second run to grow it
void ScenePanel::growRegionTo(const QVector3D& lo, const QVector3D& hi)
{
    if (!m_source) return;
    const auto setBounds = m_scene["settings"].toObject()["set_bounds"].toObject();
    if (setBounds.contains("auto_scale") && !setBounds["auto_scale"].toBool(true)) return;           // (auto scale off: the region is what the script says)
    const QStringList text{regionNumber(lo.x(), -1), regionNumber(lo.y(), -1), regionNumber(lo.z(), -1), regionNumber(hi.x(), 1), regionNumber(hi.y(), 1), regionNumber(hi.z(), 1)};
    const double nlo[3] = {lo.x(), lo.y(), lo.z()}, nhi[3] = {hi.x(), hi.y(), hi.z()};
    writeRegion(text, nlo, nhi);
}

void ScenePanel::toggleAutoScale()
{
    const auto settings = m_scene["settings"].toObject();
    const auto setBounds = settings["set_bounds"].toObject();
    const bool on = !setBounds.contains("auto_scale") || setBounds["auto_scale"].toBool(true);
    if (!setBounds.contains("span"))
    {
        // (no call yet: auto scale is on by itself; to turn it off the call is written, with the region there is)
        if (on) insertSettingLine("view.set_bounds([-10, -10, -10], [10, 10, 10], auto_scale=False)", "set_bounds", false);
        return;
    }
    const auto span = setBounds["span"].toArray();
    QString call = spanText(span);
    static const QRegularExpression autoArg(R"(\s*,\s*auto_scale\s*=\s*\w+)");
    if (on)
    {
        // (off: written as False -- in place of a True that is there)
        if (autoArg.match(call).hasMatch())
        {
            call.replace(autoArg, ", auto_scale=False");
        }
        else
        {
            const int close = call.lastIndexOf(')');
            if (close < 0) return;
            call.insert(close, ", auto_scale=False");
        }
    }
    else
    {
        // (on: written as True -- the default is not left to be guessed)
        call.replace(autoArg, ", auto_scale=True");
    }
    const QList<TextEdit> edits{TextEdit{span[0].toInt() - 1, span[1].toInt(), span[2].toInt() - 1, span[3].toInt(), call}};
    emit(editScript(edits, on ? "Auto scale off" : "Auto scale on"));
}

void ScenePanel::clearScene()
{
    m_regionFitted = false;
    m_frameAfterFit = false;
    emit(provisionalGizmo(false, QVector3D(), QList<int>()));
    m_scene = QJsonObject();
    m_predicted = false;
    m_deferred.clear();
    m_dragModels.clear();
    ++m_generation;
    m_selectedKey.clear();
    m_selectOrder.clear();
    m_reselect.clear();
    m_reselectTries = 0;
    m_pending = Pending();
    m_selectNew.clear();
    m_selectNewMore.clear();
    m_selectNewTries = 0;
    m_selectArg = QPair<QString, QString>();
    m_gizmoModes.clear();
    m_modeByLine.clear();
    m_afterRun = nullptr;
    m_editPending = false;
    m_prepareAgain = false;
    m_prepareTimer.stop();
    m_handlesTried.clear();
    m_isolated = false;
    m_isolateRestore.clear();
    m_isolatedKey.clear();
    m_isolatedName.clear();
    if (m_expandSaveTimer.isActive())
    {
        m_expandSaveTimer.stop();
        saveExpandState();          // (of the file that is left: the editor does not know the new one yet)
    }
    m_expandState.clear();
    m_sectionRename = SectionRename();
    m_startSectionRename = -1;
    rebuild();
    emit(highlightLines(QList<int>()));
    updateMultiNote();
}

QWidget* ScenePanel::typingWidget() const
{
    if (auto w = QApplication::focusWidget()) return w;
    // (no active window: what a row's name is being typed in is its editor, and what a render setting is typed in is the window's
    // widget that would have the keyboard)
    if (static_cast<SceneTree*>(m_tree)->isEditing())
        if (auto e = m_tree->indexWidget(m_tree->currentIndex())) return e;
    if (auto w = window() ? window()->focusWidget() : nullptr)
    {
        if (isAncestorOf(w)) return w;
    }
    return nullptr;
}

namespace {

// FIELDES_TIMING: how long the model tree takes to be made (what the user sees as "the tree reloads")
struct TreeTimer
{
    QElapsedTimer clock;
    const char* what;
    QTreeWidget* tree;
    explicit TreeTimer(const char* w, QTreeWidget* t) : what(w), tree(t) { clock.start(); }
    ~TreeTimer()
    {
        const char* log = std::getenv("FIELDES_TREE_LOG");       // (a file that the tests read: the stderr of a window is not caught)
        if (!std::getenv("FIELDES_TIMING") && !log) return;
        int rows = 0;
        for (QTreeWidgetItemIterator i(tree); *i; ++i) ++rows;
        if (std::getenv("FIELDES_TIMING"))
            std::cerr << "[tree] " << what << ": " << rows << " rows, " << clock.elapsed() << " ms" << std::endl;
        if (log)
        {
            if (FILE* f = std::fopen(log, "a"))
            {
                std::fprintf(f, "[tree] %s: %d rows, %lld ms\n", what, rows, static_cast<long long>(clock.elapsed()));
                std::fclose(f);
            }
        }
    }
};

}   // anonymous namespace

void ScenePanel::rebuild()
{
    TreeTimer timer("rebuild", m_tree);
    m_rebuildPending = false;
    // (for the tests: where the time of a rebuild goes, phase by phase, into FIELDES_TREE_LOG)
    QElapsedTimer phaseClock;
    phaseClock.start();
    const char* phaseLog = std::getenv("FIELDES_TREE_LOG");
    auto phase = [&](const char* name) {
        if (phaseLog)
        {
            if (FILE* f = std::fopen(phaseLog, "a"))
            {
                std::fprintf(f, "[tree]     phase %-12s %lld ms\n", name, static_cast<long long>(phaseClock.elapsed()));
                std::fclose(f);
            }
        }
        phaseClock.restart();
    };
    const int scroll = m_tree->verticalScrollBar() ? m_tree->verticalScrollBar()->value() : 0;
    // (clearing and filling the tree changes its selection; the order the rows were selected in is kept meanwhile)
    m_rebuilding = true;
    static_cast<SceneTree*>(m_tree)->resetDrop();
    // (a name that is being typed in a row: its editor is opened again on the same row, with what was typed -- the
    // selection of a row writes the lines that make it ready to be dragged, and the tree is built again when they have run)
    QString nameKey, nameText;
    int nameCursor = 0, nameSelStart = -1, nameSelLength = 0;
    if (static_cast<SceneTree*>(m_tree)->isEditing() && m_tree->currentItem())
    {
        if (auto typing = qobject_cast<QLineEdit*>(typingWidget()))
        {
            if (!typing->property("fn").isValid())
            {
                nameKey = m_tree->currentItem()->data(COL_NAME, ROLE_KEY).toString();
                if (m_tree->currentItem()->data(COL_NAME, ROLE_TYPE).toString() == "section")      // (its key changes with the name that is typed)
                    nameKey = "section@" + QString::number(m_tree->currentItem()->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt());
                nameText = typing->text();
                nameCursor = typing->cursorPosition();
                nameSelStart = typing->selectionStart();
                nameSelLength = typing->selectedText().size();
            }
        }
    }
    phase("setup");
    m_tree->clear();
    phase("clear");
    QTreeWidgetItem* toSelect = nullptr;
    QList<QTreeWidgetItem*> restore;

    // A model is dragged by its row when it is a variable that is defined once (a model that is changed again by a later
    // statement has the statements of its own that cannot be moved apart from it)
    QHash<QString, int> definitions;
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o.contains("var")) definitions[o["var"].toString()]++;
    }

    // The rows of the models are made apart from the tree and put into it once, when they are nested: a row that is in the tree makes
    // the view lay out every row that is there at each change of it (an icon, a tooltip), which made the tree of 400 models take six
    // seconds to build (14 ms for each row, 94 % of it the making of the row); made apart, the same rows take a few milliseconds
    bool detachTop = false;
    QList<QTreeWidgetItem*> topRows;
    QSet<QTreeWidgetItem*> nested;
    auto makeRow = [&](QTreeWidgetItem* parent, const QString& text, const QIcon& icon,
                       const QString& type, const QJsonObject& it, const QString& key) {
        auto row = parent ? new QTreeWidgetItem(parent) : (detachTop ? new QTreeWidgetItem() : new QTreeWidgetItem(m_tree));
        if (!parent && detachTop) topRows << row;
        row->setText(COL_NAME, text);
        row->setIcon(COL_NAME, icon);
        row->setData(COL_NAME, ROLE_ITEM, it);
        row->setData(COL_NAME, ROLE_TYPE, type);
        row->setData(COL_NAME, ROLE_KEY, key);
        const bool draggable = type == "item" && it.contains("var") && !it["failed"].toBool() &&
                               it["kind"].toString() != "failed" && definitions.value(it["var"].toString()) == 1;
        row->setFlags((row->flags() | Qt::ItemIsDragEnabled) & ~Qt::ItemIsDropEnabled);
        if (!draggable) row->setFlags(row->flags() & ~Qt::ItemIsDragEnabled);
        // (a double click on the name of a variable renames it)
        const bool renameable = type == "item" && it.contains("var") && !it["var"].toString().isEmpty();
        row->setData(COL_NAME, ROLE_RENAME, renameable ? it["var"].toString() : QString());
        if (renameable) row->setFlags(row->flags() | Qt::ItemIsEditable);
        if (key == m_selectedKey) toSelect = row;
        if (m_selectOrder.contains(key)) restore << row;
        return row;
    };

    const auto items = m_scene["items"].toArray();

    // The models an operation takes are its children: the rows of the models that a statement is the first to use (the
    // scene says which: `owner`) go under that statement's row.  The others it uses are listed, dim, as "uses x"
    QHash<QString, QSet<QString>> owned;            // (the row key of a statement -> the variables that are its children)
    for (const auto v : items)
    {
        const auto o = v.toObject();
        if (o.contains("owner") && o.contains("var")) owned[o["owner"].toString()].insert(o["var"].toString());
    }
    QHash<QString, QTreeWidgetItem*> rowOfKey;
    QHash<QTreeWidgetItem*, bool> expandedByDefault;
    QList<QPair<QTreeWidgetItem*, QString>> conditionGroups;      // (the "boundary conditions" rows, and the keys they are remembered by)

    // Render settings: the numbers are fields, typed in here (the call in the script is rewritten, or added)
    const auto settings = m_scene["settings"].toObject();
    if (!settings.isEmpty())
    {
        auto row = makeRow(nullptr, T("Render settings"), kindIcon("settings", false),
                           "settings", QJsonObject(), "settings");
        row->setForeground(COL_NAME, kDim);
        // The numbers are the code's: a click on a row selects its number in the code, ready to be typed over (as a variable's is), and they are changed there, in the code editor
        auto settingRow = [&](const QString& fn, const QString& label, const QString& value, const QString& tip) {
            const auto s = settings[fn].toObject();
            const bool set = s.contains("line");
            auto c = makeRow(row, label + "   " + value, QIcon(), "setting", s, "setting:" + fn);
            c->setData(COL_NAME, ROLE_LINE, set ? s["line"].toInt() - 1 : -1);
            c->setForeground(COL_NAME, set ? QColor(0xee, 0xe8, 0xd5) : kDim);
            c->setToolTip(COL_NAME, tip + "\n" + (set ? s["text"].toString() + "\n" + T("Click: select the number in the code, ready to be typed over.")
                                                    : T("Not set in the script (the default is shown): write the line in the code editor.")));
        };
        auto number = [](const QJsonValue& v) { return QString::number(v.toDouble(), 'g', 8); };
        const auto bounds = settings["bounds"].toObject()["value"].toArray();
        QStringList lo, hi;
        // (whole numbers, rounded so that the region still covers what it covered; two decimals only for what is under 1: see regionNumber)
        for (int k = 0; k < 3; ++k)
        {
            lo << (bounds.size() == 2 ? regionNumber(bounds[0].toArray()[k].toDouble(), -1) : QString("-10"));      // (not set: the default region)
            hi << (bounds.size() == 2 ? regionNumber(bounds[1].toArray()[k].toDouble(), 1) : QString("10"));
        }
        settingRow("set_bounds", T("Region"), "(" + lo.join(", ") + ") " + QString(QChar(0x2192)) + " (" + hi.join(", ") + ")",
                   T("The region the viewport meshes (mm): nothing outside it is drawn"));
        {
            // Auto scale: on (the default), the numbers of the region grow in the script when a model reaches out of it; off, they are as written
            const auto sb = settings["set_bounds"].toObject();
            const bool autoOn = !sb.contains("auto_scale") || sb["auto_scale"].toBool(true);
            auto c = makeRow(row, T("Auto scale") + "   " + (autoOn ? T("on") : T("off")), QIcon(), "setting", QJsonObject(), "setting:auto_scale");
            c->setData(COL_NAME, ROLE_LINE, -1);
            c->setForeground(COL_NAME, autoOn ? QColor(0xee, 0xe8, 0xd5) : kDim);
            c->setToolTip(COL_NAME, T("auto_scale=True (the default): the region follows the models in the script -- it grows when a model reaches out of it, as you move it or type it out, and shrinks when the models get much smaller -- and every model is meshed at its own resolution, scaled by its size next to the region.\n"
                                    "auto_scale=False: the region is exactly what the script says, nothing outside it is drawn, and every model is meshed at the scene's resolution.  Click to switch."));
        }
        const auto res = settings["resolution"].toObject(), qual = settings["quality"].toObject();
        settingRow("set_resolution", T("Resolution"), res.contains("value") ? number(res["value"]) : QString("10"),
                   T("Samples per mm: more is a finer picture and a slower one"));
        settingRow("set_quality", T("Quality"), qual.contains("value") ? number(qual["value"]) : QString("8"),
                   T("How carefully the surface is followed (8 is the default)"));
        row->setExpanded(m_expandState.value("settings", false));
    }
    const auto region = settings["bounds"].toObject()["value"].toArray();
    phase("settings");
    detachTop = true;           // (the settings row is in the tree: its fields are widgets; the rows of the models come apart)

    // Which imports list their parts as rows (the part variables are shown
    // there rather than again at the top level)
    QSet<int> partLists;
    QList<QPair<QTreeWidgetItem*, QJsonObject>> partResolutions;      // (part rows that have a resolution of their own: see below)
    QHash<QTreeWidgetItem*, QString> partNotes;                       // (and what is to be said in that row: a mesh has no resolution to change)
    for (const auto v : items)
    {
        const auto it = v.toObject();
        if (it["kind"].toString() == "import" && it.contains("list_var"))
        {
            partLists << it["line"].toInt();
        }
    }

    for (const auto v : items)
    {
        const auto it = v.toObject();
        const QString kind = it["kind"].toString();
        const bool failed = it["failed"].toBool() || kind == "failed";
        const QString key = keyOf(it);
        if (it.contains("part_of") && partLists.contains(it["part_of"].toInt()))
        {
            continue;
        }

        QString text;
        if (kind == "import")
        {
            text = it["label"].toString();
            if (it.contains("var")) text += "  " + QString(QChar(0x2192)) + " " + it["var"].toString();
            else if (it.contains("list_var")) text += "  " + QString(QChar(0x2192)) + " " + it["list_var"].toString();
        }
        else if (kind == "display")
        {
            text = it["label"].toString();
        }
        else
        {
            text = it["var"].toString();
        }

        auto row = makeRow(nullptr, text, itemIcon(it, failed), "item", it, key);
        rowOfKey[key] = row;
        QString tip = it["text"].toString();
        if (it.contains("path")) tip = it["path"].toString() + "\n" + tip;
        {   // (what kind of thing it is, first)
            const QString type = it["type"].toString(kind == "import" ? "import" : QString());
            if (!type.isEmpty() && !failed)
            {
                QString head = TypeIcons::label(type, it["domain"].toString());
                // (a primitive stands on its own; an operation is made of other models, its children)
                if (it["role"].toString() == "operation") head += T("  ·  operation");
                else if (it["role"].toString() == "primitive") head += T("  ·  primitive");
                if (it["has_var"].toBool() || it.contains("handles")) head += T("  ·  can be dragged");
                if (it.contains("block")) head += T("  ·  block %1").arg(it["block"].toString());
                tip = head + "\n" + tip;
            }
        }
        if (it.contains("unit_mm") && it["unit_mm"].toDouble() != 1.0 &&
            it["units"].toString() != "file")
        {
            tip += T("\nUnits converted (%1 mm per unit)").arg(it["unit_mm"].toDouble());
        }
        if (it.contains("bounds")) tip += "\n" + T("Size: %1").arg(sizeText(it["bounds"].toArray()));
        if (it.contains("error")) tip += "\n" + it["error"].toString();
        const QString note = it["note"].toString();
        if (!note.isEmpty()) tip += "\n" + note;
        row->setToolTip(COL_NAME, tip.trimmed());
        if (failed) row->setForeground(COL_NAME, QColor(0xdc, 0x6e, 0x5e));
        else if (note.contains("NOT watertight") || note.contains(" across:"))
        {
            // Imported, but worth a look (open mesh / suspicious size)
            row->setForeground(COL_NAME, QColor(0xe0, 0xb0, 0x50));
        }
        if (kind == "display" && !it["visible"].toBool()) row->setForeground(COL_NAME, kDim);
        if (!failed && it["visible"].toBool() && it.contains("bounds") && region.size() == 2 &&
            !boxesOverlap(it["bounds"].toArray(), region))
        {
            // Displayed, but nothing of it is inside the render region
            row->setForeground(COL_NAME, kDim);
            row->setToolTip(COL_NAME, row->toolTip(COL_NAME) + "\n" + T("Outside the render region"));
        }

        // (a material, a lattice cell ...: nothing to draw, so no eye and no render cache)
        const bool displayable = !(it.contains("displayable") && !it["displayable"].toBool());
        // Visibility eye
        const bool hasEye = !failed && displayable && (it.contains("var") || kind == "display");
        if (hasEye)
        {
            const bool visible = it["visible"].toBool();
            row->setIcon(COL_EYE, eyeIcon(visible));
            row->setData(COL_EYE, Qt::UserRole, visible);
            row->setToolTip(COL_EYE, visible ? T("Hide") : T("Show"));
        }
        if (!failed && kind == "import" && it.contains("parts"))
        {
            const auto importParts = it["parts"].toArray();
            const int importCurrent = it.contains("index") ? it["index"].toInt() : -1;
            bool anyPart = false, anyShown = false;
            for (int k = 0; k < importParts.size(); ++k)
            {
                const QJsonObject p = importParts[k].toObject();
                if (!p["ok"].toBool()) continue;
                anyPart = true;
                const QJsonObject boundPart = p.contains("var") ? itemForVar(p["var"].toString()) : QJsonObject();
                if (!boundPart.isEmpty() ? boundPart["visible"].toBool() : (k == importCurrent && it["visible"].toBool())) anyShown = true;
            }
            if (anyPart)
            {
                row->setIcon(COL_EYE, eyeIcon(anyShown));
                row->setData(COL_EYE, Qt::UserRole, anyShown);
                row->setToolTip(COL_EYE, anyShown ? T("Hide all its parts") : T("Show all its parts"));
            }
        }
        // (the assembly -- the import row the parts are nested under -- has no eye: it is the file, not something drawn; each of its
        // parts has its own eye, in its own row below)

        // A model whose surfaces cannot be pulled: an orange dot, and why
        if (!failed && kind != "import")
        {
            const QString why = noDragReason(it, false);
            if (!why.isEmpty())
            {
                row->setIcon(COL_DOT, dragDotIcon());
                row->setToolTip(COL_DOT, why);
            }
        }

        // Handles: how it is edited by dragging in the view (a button cycling the three ways)
        if (!failed && it.contains("var") && kind != "display" && !it["reassigned"].toBool())
        {
            // (every model can be locked, whatever it is -- an analysis, a condition, a point: the gizmo's mode is only for what has a gizmo)
            // (a profile, a polyline or a spline has no numbers of its own, but it has the mode of its gizmo: the shared gizmo of its points)
            if (!it["no_gizmo"].toBool() || it["outline"].toBool()) setModeButton(row, it);
            setLockButton(row, it);
        }
        else if (!failed && kind == "display" && it["can_name"].toBool() && it["visible"].toBool())
        {
            // (a displayed expression has no name: the button gives it one first)
            setModeButton(row, it);
            setLockButton(row, it);
        }

        // Render cache: keeps the shape's mesh (a button writing and deleting `x = render_cache(x)`)
        if (!failed && displayable && ((it.contains("var") && kind != "display" && !it["reassigned"].toBool()) ||
                        (kind == "display" && it["can_name"].toBool() && it["visible"].toBool())))
        {
            setCacheButton(row, it);
        }

        // Reset: an import back to the file (its cache deleted, its handle edits removed)
        if (kind == "import" && !failed && it.contains("path") && isStepImport(it))
        {
            row->setIcon(COL_RESET, resetIcon());
            row->setToolTip(COL_RESET, T("Reset: clear the cache and handle edits"));
        }

        // Action: reimport for imports
        if (kind == "import")
        {
            row->setIcon(COL_ACTION, reimportIcon());
            row->setToolTip(COL_ACTION, T("Reimport the file"));
        }

        // Delete: its statements go from the script
        row->setIcon(COL_DELETE, deleteIcon());
        row->setToolTip(COL_DELETE, T("Delete from script"));

        // Children: parts of an import, inputs of a shape
        const auto parts = it["parts"].toArray();
        if (kind == "import" && (parts.size() > 1 || it.contains("list_var")))
        {
            const int current = it.contains("index") ? it["index"].toInt() : -1;
            for (const auto pv : parts)
            {
                const auto p = pv.toObject();
                const int k = p["index"].toInt();
                const bool ok = p["ok"].toBool();
                // Its occurrence in the file's assembly, e.g. "M3x10-Screw:2"
                // from "Drive:1/Motor:1/M3x10-Screw:2"
                const QString path = p["name"].toString();
                const QString shortName = path.section('/', -1);
                QString t = p.contains("var") ? p["var"].toString() : T("part %1").arg(k);
                if (!shortName.isEmpty()) t += QString("  ·  ") + shortName;
                else if (p.contains("var")) t += T("   (part %1)").arg(k);
                if (k == current) t += "  *";
                // (a cube for a part that is rebuilt from its faces -- its faces can be dragged -- and a triangle cut into triangles for
                // one that is a mesh, tessellated: only its gizmo moves it)
                const bool tessPart = ok && p["method"].toString() == "tessellate";
                // (a body that has no surface in the file: nothing to import, which is not a failure of the import -- it is shown dimmed,
                // not struck through in red)
                const bool emptyPart = !ok && p["empty"].toBool();
                auto c = makeRow(row, t, kindIcon(emptyPart ? "part_empty" : tessPart ? "part_mesh" : "part", !ok && !emptyPart), "part", it,
                                 key + "#" + QString::number(k));
                c->setData(COL_NAME, ROLE_PART, k);
                QString ptip = T("Size: %1").arg(sizeText(p["bounds"].toArray()));
                ptip = T("Part %1").arg(k) + (path.isEmpty() ? "" : ": " + path) + "\n" + ptip;
                // How it was imported (import_model chooses per part: see fieldes.stdlib.importing)
                if (p.contains("method"))
                {
                    const bool tess = p["method"].toString() == "tessellate";
                    const int share = int(std::lround(100.0 * p["free_form"].toDouble()));
                    if (!tess)
                    {
                        ptip += T("\nReconstructed (a cube): %1 % of its surface is free-form").arg(share);
                        if (p.contains("fit"))
                            ptip += T(", its fitted faces off by %1 % of their size at most").arg(100.0 * p["fit"].toDouble(), 0, 'g', 2);
                        ptip += T("\nIts gizmo moves it, and its faces can be dragged");
                    }
                    else
                    {
                        if (p["surface"].toBool())
                            ptip += T("\nTessellated (a mesh): a surface body (a sheet of faces: no inside to reconstruct)");
                        else if (p.contains("poor_fit"))
                            ptip += T("\nTessellated (a mesh): its free-form faces were fitted %1 % of their size off, which shows; "
                                            "its exact surface is used instead").arg(100.0 * p["poor_fit"].toDouble(), 0, 'g', 2);
                        else
                            ptip += T("\nTessellated (a mesh): %1 % of its surface is free-form").arg(share);
                        ptip += T("\nIts gizmo moves it; its faces cannot be dragged (a mesh has none)");
                    }
                }
                const QJsonObject bound = p.contains("var") ? itemForVar(p["var"].toString())
                                                            : QJsonObject();
                // (a resolution of its own that the script gives the part: its row is made under this one, once the rows are in the tree)
                if (!bound.isEmpty() && bound.contains("custom_resolution") && !bound["failed"].toBool())
                {
                    partResolutions << qMakePair(c, bound);
                    if (tessPart) partNotes[c] = T("a mesh");
                }
                // A part that is in the script is a model like any other: it is dragged (onto an operation, between models)
                // from its row here as from its own
                if (ok && !bound.isEmpty() && !bound["failed"].toBool() && bound["kind"].toString() != "failed" &&
                    definitions.value(bound["var"].toString()) == 1)
                {
                    c->setFlags(c->flags() | Qt::ItemIsDragEnabled);
                }
                // Handles work on a part that is in the script (as a variable)
                const QJsonObject target = gizmoTarget(it, k);
                // (a mesh has no faces to pull, and a part with more numbers than FielDes makes draggable cannot be pulled either:
                // the dot says so from the start, which parts have handles and which have not)
                if (ok)
                {
                    const QString why = tessPart ? noDragReason(QJsonObject(), true) : noDragReason(target, false);
                    if (!why.isEmpty())
                    {
                        c->setIcon(COL_DOT, dragDotIcon());
                        c->setToolTip(COL_DOT, why);
                    }
                }
                if (ok && !target.isEmpty())
                {
                    QJsonObject modeTarget = target;
                    if (tessPart) modeTarget["tessellated"] = true;
                    setModeButton(c, modeTarget);
                    setLockButton(c, target);
                    setCacheButton(c, target);
                }
                // Reimport: back to what the file says (its handle edits gone), the file read again
                if (ok && isStepImport(it))
                {
                    c->setIcon(COL_RESET, reimportIcon());
                    c->setToolTip(COL_RESET, T("Reimport this part"));
                }
                // Delete: the part's variable (a part that is not in the script has nothing to delete)
                if (!bound.isEmpty())
                {
                    c->setIcon(COL_DELETE, deleteIcon());
                    c->setToolTip(COL_DELETE, T("Delete this part from the script"));
                }
                const bool partVisible = !bound.isEmpty() ? bound["visible"].toBool()
                                         : (k == current && it["visible"].toBool());
                if (ok && !partVisible) c->setForeground(COL_NAME, kDim);
                if (ok)
                {
                    // (the eye of a part: hides or shows it when it is a model of the script; for one that is not yet, it adds it)
                    c->setIcon(COL_EYE, eyeIcon(partVisible));
                    c->setData(COL_EYE, Qt::UserRole, partVisible);
                    c->setToolTip(COL_EYE, !bound.isEmpty() ? (partVisible ? T("Hide") : T("Show"))
                                                            : T("Show (adds it to the script)"));
                }
                if (ok && partVisible && region.size() == 2 &&
                    !boxesOverlap(p["bounds"].toArray(), region))
                {
                    c->setForeground(COL_NAME, kDim);
                    ptip += T("\nOutside the render region");
                }
                if (emptyPart)
                {
                    c->setForeground(COL_NAME, kDim);
                    ptip = T("Part %1%2 is empty: the file lists this body but gives it no surface, so there is nothing to import.\n"
                                   "It is not an error of your script; the parts after it keep their numbers.")
                               .arg(k).arg(path.isEmpty() ? QString() : " (" + path + ")");
                }
                else if (!ok)
                {
                    c->setForeground(COL_NAME, QColor(0xdc, 0x6e, 0x5e));
                    ptip = p["error"].toString();
                }
                else if (it.contains("index"))
                {
                    const bool inUse = (k == current);
                    ptip += inUse ? T("\nIn use") : T("\nDouble-click: use this part");
                }
                else if (!p.contains("var"))
                {
                    ptip += T("\nDouble-click: add to the script");
                }
                c->setToolTip(COL_NAME, ptip);
            }
            bool anyBound = false;
            for (const auto pv : parts) anyBound |= pv.toObject().contains("var");
            expandedByDefault[row] = parts.size() <= 8 || anyBound;
        }
        // The models it uses and does not own: shadows of their rows (what it owns is its children, put under it below).
        // A shadow is a reference of this statement to the model: dragged away, it takes the model out of this call only
        const QSet<QString> mine = owned.value(key);
        bool anyUses = false;
        for (const auto d : it["deps"].toArray())
        {
            if (mine.contains(d.toString())) continue;
            if (d.toString() == it["attribute_of"].toString()) continue;        // (`x = result.von_mises`: a property of the model, not made of it)
            const QJsonObject ref = itemBefore(d.toString(), it["line"].toInt());
            auto c = makeRow(row, d.toString(), ref.isEmpty() ? QIcon() : fadedIcon(itemIcon(ref, false)), "dep", it,
                             key + ">" + d.toString());
            c->setForeground(COL_NAME, QColor(kDim.red(), kDim.green(), kDim.blue(), 150));
            c->setData(COL_NAME, ROLE_PART, d.toString());
            if (!ref.isEmpty() && ref.contains("var") && !ref["failed"].toBool()) c->setFlags(c->flags() | Qt::ItemIsDragEnabled);
            c->setIcon(COL_DELETE, deleteIcon());
            c->setToolTip(COL_DELETE, T("Take %1 out of %2: its reference here goes, the model stays (D does the same)")
                                         .arg(d.toString(), it["var"].toString()));
            c->setToolTip(COL_NAME, T("%1 is used here too (its own row is under another statement).\n"
                                   "Drag this shadow to another operation to move the reference there, or out to take it out of this "
                                   "call; Ctrl+drag copies it.  Click: select %1").arg(d.toString()));
            anyUses = true;
        }
        // The placeholders of a statement the run stopped before (`...` where an argument goes): a row each, to drop a model on
        {
            const QJsonArray holes = it["holes"].toArray();
            for (int k = 0; k < holes.size(); ++k)
            {
                const QString param = holes[k].toObject()["param"].toString();
                auto c = makeRow(row, param.isEmpty() ? T("placeholder") : param, holeIcon(), "hole", it, key + ">hole" + QString::number(k));
                c->setData(COL_NAME, ROLE_PART, k);
                c->setForeground(COL_NAME, QColor(0xf0, 0xa0, 0x40));
                c->setToolTip(COL_NAME, T("To run the script, write what goes here in %1 (the three dots): click this row to select them in the code editor.\n"
                                       "A model dropped on this row takes their place.").arg(it["var"].toString()));
                anyUses = true;
            }
        }
        // The arguments the call is written with, as the code reads: a row each (a model that is an argument is a row of its own, above, and so
        // is a placeholder).  A click selects the value in the code, ready to be replaced
        {
            const QJsonArray args = it["args"].toArray();
            for (int k = 0; k < args.size(); ++k)
            {
                const QJsonObject a = args[k].toObject();
                const QString param = a["param"].toString();
                const QString value = a["text"].toString().simplified();
                auto c = makeRow(row, param.isEmpty() ? value : param + " = " + value, argIcon(), "arg", it, key + ">arg" + QString::number(k));
                c->setData(COL_NAME, ROLE_PART, k);
                c->setForeground(COL_NAME, QColor(0xb4, 0xc0, 0xc0));
                c->setToolTip(COL_NAME, T("An argument of %1: click it to select it in the code editor, where it is replaced by typing.").arg(it["var"].toString().isEmpty() ? it["label"].toString() : it["var"].toString())
                                           + "\n" + a["text"].toString());
                if (a["points_position"].toBool())
                {
                    c->setToolTip(COL_NAME, T("The position of %1 is the middle of its points. Click to write it into the call; change the number in the code and every point moves by the difference.").arg(it["var"].toString()));
                }
                else if (a["default"].toBool())
                {
                    // (a placement argument that is not written: it has its default and is shown dimmed; a click writes it, with the others of the gizmo, and selects it)
                    c->setForeground(COL_NAME, QColor(kDim.red(), kDim.green(), kDim.blue(), 190));
                    c->setToolTip(COL_NAME, T("%1 is not written in the call: it has its default, %2.\nClick to write it (with the others of the gizmo) and select it in the code editor.")
                                               .arg(param, a["text"].toString()));
                }
            }
        }
        // (what a model uses -- its inputs, the models it is made of, the arguments of its call -- is shown when the user opens the row: a new model is closed.  Only a row that holds a
        // placeholder is open, and an import with its parts, see below)
    }
    phase("items");
    // The plain Python of the script (outline.py `python`): an if, a loop, a function, a class at the top level is a row of its own -- the tree is a picture of the code --, movable among the
    // rows of the top level to structure the script; what is in it stands under it, LOCKED (it cannot be moved, dragged to or edited here: the code is edited in the code editor).  A click on
    // the name of a variable inside selects it in the code, ready to be replaced
    QList<QTreeWidgetItem*> pythonRows;
    {
        std::function<void(QTreeWidgetItem*, const QJsonArray&, const QString&)> addKids = [&](QTreeWidgetItem* parent, const QJsonArray& kids, const QString& path) {
            for (int k = 0; k < kids.size(); ++k)
            {
                const QJsonObject c = kids[k].toObject();
                if (!c.contains("line")) continue;
                const QString kind = c["kind"].toString();
                // (a model that the block holds as a child is not listed again as a name it uses)
                if (kind == "uses" && owned.value(path).contains(c["label"].toString())) continue;
                const QString ckey = path + ">" + QString::number(k);
                auto row = makeRow(parent, c["label"].toString(), pythonIcon(kind == "block" ? c["type"].toString() : kind), "pychild", c, ckey);
                row->setFlags(row->flags() & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
                if (kind == "uses" || kind == "more") row->setForeground(COL_NAME, kDim);
                else if (kind == "stmt") row->setForeground(COL_NAME, QColor(0xb4, 0xc0, 0xc0));
                else row->setForeground(COL_NAME, QColor(0xa8, 0xab, 0xe0));
                const bool name = kind == "var" || kind == "loopvar" || kind == "param" || kind == "uses";
                row->setToolTip(COL_NAME, T("Locked here: Python is edited in the code editor, not in the tree.") + "\n" +
                                          (name ? T("Click: select it in the code, ready to be replaced by typing.") : T("Click: select it in the code.")) + "\n" + c["text"].toString());
                if (kind == "hole")          // (the three dots of the block's header: a placeholder row like any other -- a click selects them, typing takes their place)
                {
                    row->setIcon(COL_NAME, holeIcon());
                    row->setForeground(COL_NAME, QColor(0xf0, 0xa0, 0x40));
                    row->setToolTip(COL_NAME, T("To run the script, write what goes here in %1 (the three dots): click this row to select them in the code editor.").arg(parent->text(COL_NAME)) + "\n" + c["text"].toString());
                }
                if (c.contains("children")) addKids(row, c["children"].toArray(), ckey);
            }
        };
        for (const auto v : m_scene["python"].toArray())
        {
            const QJsonObject pb = v.toObject();
            if (!pb.contains("line")) continue;
            const QString pkey = "python@" + QString::number(pb["line"].toInt());
            auto row = makeRow(nullptr, pb["label"].toString(), pythonIcon(pb["type"].toString()), "python", pb, pkey);
            row->setFlags((row->flags() | Qt::ItemIsDragEnabled) & ~(Qt::ItemIsDropEnabled | Qt::ItemIsEditable));
            row->setForeground(COL_NAME, QColor(0xa8, 0xab, 0xe0));
            row->setToolTip(COL_NAME, T("Python code of the script: an if, a loop, a function or a class.  The tree shows what is in it; it is edited in the code editor.\n"
                                      "Drag it among the top-level rows to move it.  Click: go to it in the code.") + "\n" + pb["text"].toString());
            pythonRows << row;
            rowOfKey[pkey] = row;          // (a loop, an if or a with is a user of the models it reads: the models directly above it that it reads are its children -- `owner` is "python@line")
            addKids(row, pb["children"].toArray(), pkey);
        }
        // (the rows of the models and of the blocks stand in the order of the script)
        if (!pythonRows.isEmpty())
        {
            std::stable_sort(topRows.begin(), topRows.end(), [](QTreeWidgetItem* a, QTreeWidgetItem* b) {
                return a->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt() < b->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt();
            });
        }
    }
    // The nesting: each owned model's row goes under its owner's.  Under a statement the rows of the models it is given stand
    // in the order of its arguments (the owned ones and the shadows alike), then what it uses otherwise
    QHash<QTreeWidgetItem*, QList<QTreeWidgetItem*>> owning;
    for (const auto v : items)
    {
        const auto it = v.toObject();
        if (!it.contains("owner")) continue;
        QTreeWidgetItem* child = rowOfKey.value(keyOf(it));
        QTreeWidgetItem* parent = rowOfKey.value(it["owner"].toString());
        if (!child || !parent || child == parent || nested.contains(child)) continue;
        // (an owner is a later statement than what it owns, so a row is never put under its own child)
        nested.insert(child);
        owning[parent] << child;
    }
    for (auto parent : rowOfKey)
    {
        if (parent->childCount() == 0 && owning.value(parent).isEmpty()) continue;
        const auto pit = parent->data(COL_NAME, ROLE_ITEM).toJsonObject();
        // (what the call is given, in the order it is written: the models, the placeholders and the other arguments stand in their places in it)
        QHash<QString, qint64> positionOfName;
        auto positionOf = [](const QJsonArray& span) { return span.size() >= 2 ? qint64(span[0].toInt()) * 100000 + span[1].toInt() : qint64(1) << 40; };
        for (const auto iv : pit["inputs"].toArray())
        {
            const QJsonObject in = iv.toObject();
            const qint64 at = positionOf(in["span"].toArray());
            if (!positionOfName.contains(in["name"].toString()) || at < positionOfName[in["name"].toString()]) positionOfName[in["name"].toString()] = at;
        }
        QList<QTreeWidgetItem*> rows, others;
        while (parent->childCount() > 0)
        {
            auto c = parent->takeChild(0);
            const QString t = c->data(COL_NAME, ROLE_TYPE).toString();
            (t == "dep" || t == "hole" || t == "arg" ? rows : others) << c;
        }
        rows << owning.value(parent);
        auto place = [&](QTreeWidgetItem* c) -> qint64 {
            const QString t = c->data(COL_NAME, ROLE_TYPE).toString();
            if (t == "arg")
            {
                const QJsonObject a = pit["args"].toArray()[c->data(COL_NAME, ROLE_PART).toInt()].toObject();
                // (the placement rows stand together, after the other arguments and in one order -- position, rotation, scale, alpha, origin -- whichever of them the call writes)
                static const QStringList placement = {"position", "rotation", "scale", "alpha", "origin"};
                const int k = placement.indexOf(a["param"].toString());
                return k >= 0 ? (qint64(1) << 39) + k : positionOf(a["span"].toArray());
            }
            if (t == "hole")
                return positionOf(pit["holes"].toArray()[c->data(COL_NAME, ROLE_PART).toInt()].toObject()["span"].toArray());
            const bool shadow = t == "dep";
            const QString name = shadow ? c->data(COL_NAME, ROLE_PART).toString()
                                        : c->data(COL_NAME, ROLE_ITEM).toJsonObject()["var"].toString();
            return positionOfName.value(name, qint64(1) << 40);
        };
        std::stable_sort(rows.begin(), rows.end(), [&](QTreeWidgetItem* a, QTreeWidgetItem* b) { return place(a) < place(b); });
        // The conditions of a simulation -- and a placeholder for each kind of them it still waits for -- stand under one row of their
        // own, "boundary conditions": its eye shows or hides every one of them at once.  Each condition keeps its own row, its own eye,
        // and shows itself on its own.  The kinds stand in the order the simulation takes them (supports, loads ... / inlets, outlets ...)
        {
            const QJsonArray holesOf = pit["holes"].toArray();
            QStringList slotOrder;
            for (const auto sv : pit["slots"].toObject()["params"].toArray()) slotOrder << sv.toString();
            QList<QTreeWidgetItem*> group;
            QHash<QTreeWidgetItem*, QString> roleOf;
            for (auto c : rows)
            {
                const QString t = c->data(COL_NAME, ROLE_TYPE).toString();
                QString role;
                bool isCondition = false;
                if (t == "arg")
                {
                    continue;
                }
                else if (t == "hole")
                {
                    const QJsonObject h = holesOf[c->data(COL_NAME, ROLE_PART).toInt()].toObject();
                    if (h["list"].toBool()) { isCondition = true; role = h["param"].toString(); }
                }
                else
                {
                    const QJsonObject m = t == "dep" ? itemBefore(c->data(COL_NAME, ROLE_PART).toString(), pit["line"].toInt())
                                                     : c->data(COL_NAME, ROLE_ITEM).toJsonObject();
                    if (m["type"].toString() == "conditions") { isCondition = true; role = m["condition_role"].toString(); }
                }
                if (!isCondition) continue;
                group << c;
                roleOf[c] = role;
            }
            if (!group.isEmpty())
            {
                std::stable_sort(group.begin(), group.end(), [&](QTreeWidgetItem* a, QTreeWidgetItem* b) {
                    const int x = slotOrder.indexOf(roleOf[a]), y = slotOrder.indexOf(roleOf[b]);
                    return (x < 0 ? 1000 : x) < (y < 0 ? 1000 : y);
                });
                int at = int(rows.size());
                for (auto c : group) at = std::min(at, int(rows.indexOf(c)));
                for (auto c : group) rows.removeAll(c);
                const QString gkey = parent->data(COL_NAME, ROLE_KEY).toString() + ">bc";
                auto g = makeRow(nullptr, T("boundary conditions"), TypeIcons::icon("conditions", false, pit["domain"].toString()), "bcgroup", pit, gkey);
                nested.insert(g);
                conditionGroups << qMakePair(g, gkey);
                g->setToolTip(COL_NAME, T("The conditions of %1: a placeholder for every kind it takes, and the conditions in them.\n"
                                        "The eye shows or hides all of them at once; each condition has its own eye and shows itself on its own.\n"
                                        "Conditions dropped here go in the input of their kind.").arg(pit["var"].toString()));
                QSet<QString> counted;
                int shown = 0, total = 0;
                for (auto c : group)
                {
                    g->addChild(c);
                    const QString t = c->data(COL_NAME, ROLE_TYPE).toString();
                    if (t == "hole") continue;
                    const QJsonObject m = t == "dep" ? itemBefore(c->data(COL_NAME, ROLE_PART).toString(), pit["line"].toInt())
                                                     : c->data(COL_NAME, ROLE_ITEM).toJsonObject();
                    if (!m.contains("var") || m["failed"].toBool() || (m.contains("displayable") && !m["displayable"].toBool())) continue;
                    if (counted.contains(keyOf(m))) continue;
                    counted.insert(keyOf(m));
                    ++total;
                    if (m["visible"].toBool()) ++shown;
                }
                if (total > 0)
                {
                    const bool all = shown == total;
                    g->setIcon(COL_EYE, eyeIcon(all));
                    g->setData(COL_EYE, Qt::UserRole, all);
                    g->setToolTip(COL_EYE, all ? T("Hide all the boundary conditions") : T("Show all the boundary conditions"));
                    if (shown == 0) g->setForeground(COL_NAME, kDim);
                }
                rows.insert(std::min(at, int(rows.size())), g);
            }
        }
        // (the models that a block of Python holds stand above what is in it, as they stand above it in the script)
        if (parent->data(COL_NAME, ROLE_TYPE).toString() == "python")
        {
            for (auto c : rows) parent->addChild(c);
            for (auto c : others) parent->addChild(c);
        }
        else
        {
            for (auto c : others) parent->addChild(c);
            for (auto c : rows) parent->addChild(c);
        }
    }
    QList<QTreeWidgetItem*> sectionRows;
    {
        // Every row that is not under another goes into the tree, all at once.  The sections -- the comments `# SECTION name` -- are rows
        // of their own, and the rows that stand below one in the script (up to the next) stand under it
        const QJsonArray sections = m_scene["sections"].toArray();
        for (int s = 0; s < sections.size(); ++s)
        {
            const QJsonObject so = sections[s].toObject();
            const QString name = so["name"].toString();
            const QString key = sectionKey(s);
            auto row = new QTreeWidgetItem();
            row->setText(COL_NAME, name.isEmpty() ? T("(unnamed section)") : name);
            row->setIcon(COL_NAME, sectionIcon());
            row->setData(COL_NAME, ROLE_ITEM, so);
            row->setData(COL_NAME, ROLE_TYPE, "section");
            row->setData(COL_NAME, ROLE_KEY, key);
            row->setData(COL_NAME, ROLE_RENAME, name);
            row->setData(COL_NAME, ROLE_LINE, so["line"].toInt() - 1);
            row->setFlags((row->flags() | Qt::ItemIsEditable) & ~(Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled));
            row->setForeground(COL_NAME, QColor(0x2a, 0xa1, 0x98));
            QFont bold = row->font(COL_NAME);
            bold.setBold(true);
            row->setFont(COL_NAME, bold);
            row->setIcon(COL_DELETE, deleteIcon());
            row->setToolTip(COL_DELETE, T("Delete the heading of this section: the models in it stay"));
            row->setToolTip(COL_NAME, T("A section of the script (the comment `# SECTION name`).\n"
                                        "Double-click: rename it.  The arrow closes it here and in the code editor.  Click: go to it in the code."));
            if (key == m_selectedKey) toSelect = row;
            if (m_selectOrder.contains(key)) restore << row;
            sectionRows << row;
        }
        QList<QTreeWidgetItem*> top;
        int s = -1;
        QTreeWidgetItem* in = nullptr;
        for (auto r : topRows)
        {
            if (nested.contains(r)) continue;
            const int line = r->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt();
            while (s + 1 < sectionRows.size() && sections[s + 1].toObject()["line"].toInt() <= line)
            {
                in = sectionRows[++s];
                top << in;
            }
            if (in) in->addChild(r);
            else top << r;
        }
        while (s + 1 < sectionRows.size()) top << sectionRows[++s];
        m_tree->addTopLevelItems(top);
    }
    phase("nesting");
    // The property rows of the models.  They are made here, once the rows are in their order: a row that is taken out of its parent and put back
    // (above) is given back without its widgets
    auto addResolutionRow = [&](QTreeWidgetItem* row, const QJsonObject& it, const QString& meshNote = QString()) {
        // A property of the model, a child row: the resolution it is meshed at -- the number of the scene's resolution, for this model alone (and scaled by its size as that is).  It is an
        // argument like any other: a click selects the number in the code (the line `x = custom_resolution(x, number)`), ready to be replaced by typing; the bin takes the line away
        const auto cr = it["custom_resolution"].toObject();
        const QString var = it["var"].toString();
        const QString fn = "custom_resolution:" + var;
        auto c = makeRow(row, QString(), QIcon(), "setting", cr, "setting:" + fn);
        c->setData(COL_NAME, ROLE_LINE, cr["line"].toInt() - 1);
        c->setToolTip(COL_NAME, T("A resolution of its own for %1: the number the scene's resolution is, for this model alone (it is made finer for a small model as the scene's is). "
                                "Click it to select the number in the code and type another; the bin deletes the line").arg(var) + "\n" + cr["text"].toString());
        c->setFirstColumnSpanned(true);
        c->setIcon(COL_NAME, argIcon());            // (the tag of an argument row: it is one -- the label is laid out after the icon, where the text of the other rows begins)
        auto w = new QWidget;
        w->setStyleSheet("background: transparent;");
        auto lay = new QHBoxLayout(w);
        lay->setContentsMargins(kArgTextIndent, 0, 2, 0);
        lay->setSpacing(3);
        const QString shown = cr["value"].isDouble() ? QString::number(cr["value"].toDouble(), 'g', 8) : QString();
        auto lab = new QLabel(shown.isEmpty() ? QStringLiteral("custom_resolution") : "custom_resolution = " + shown);
        lab->setAttribute(Qt::WA_TransparentForMouseEvents);
        lab->setStyleSheet("color: #b4c0c0; font-size: 8.5pt; padding: 0px;");
        lay->addWidget(lab);
        if (!meshNote.isEmpty())
        {
            // A part that was imported as a mesh (tessellated) is drawn from its own triangles: there is nothing to mesh, so no resolution
            // changes how it looks
            auto mesh = new QLabel("(" + meshNote + ")");
            mesh->setStyleSheet("color: #93a1a1; font-size: 8.5pt; padding: 0px;");
            mesh->setToolTip(T("This part was imported as a mesh: it is drawn from its own triangles, not meshed from a field, so a resolution "
                             "does not change how it looks."));
            lay->addWidget(mesh);
        }
        lay->addStretch(1);
        auto bin = new QToolButton;
        bin->setIcon(deleteIcon());
        bin->setIconSize(QSize(16, 16));
        bin->setFixedSize(20, 20);
        bin->setAutoRaise(true);
        bin->setToolTip(T("Delete this line (the model is drawn at the scene's resolution again)"));
        connect(bin, &QToolButton::clicked, this, [this, c] { deleteRow(c); });
        lay->addWidget(bin);
        m_tree->setItemWidget(c, COL_NAME, w);
    };
    for (auto row : rowOfKey)
    {
        const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        if (it.contains("custom_resolution") && it.contains("var") && !it["failed"].toBool()) addResolutionRow(row, it);
    }
    // (a part of an import that the script has as a variable is a row of its own under the import, not a model row: its resolution is
    // a row under it, the same one)
    for (const auto& pr : partResolutions)
    {
        addResolutionRow(pr.first, pr.second, partNotes.value(pr.first));
        pr.first->setExpanded(m_expandState.value(pr.first->data(COL_NAME, ROLE_KEY).toString(), true));
    }
    phase("properties");
    // (a row's expansion is a property of its place in the view: set once the rows are where they stay)
    for (auto row : rowOfKey)
    {
        if (row->childCount() == 0) continue;
        // (a model is closed until the user opens it -- its inputs and its arguments, the placement among them, are in it -- and stays as the user left it)
        row->setExpanded(m_expandState.value(row->data(COL_NAME, ROLE_KEY).toString(), expandedByDefault.value(row, false)));
    }
    for (const auto& g : conditionGroups) g.first->setExpanded(m_expandState.value(g.second, true));
    for (auto row : sectionRows)
    {
        if (row->childCount() > 0) row->setExpanded(m_expandState.value(row->data(COL_NAME, ROLE_KEY).toString(), true));
    }
    {
        // (a block of Python is open when what it holds is short; what the user chose is kept, by the row's key)
        std::function<void(QTreeWidgetItem*)> openPython = [&](QTreeWidgetItem* r) {
            if (r->childCount() == 0) return;
            r->setExpanded(m_expandState.value(r->data(COL_NAME, ROLE_KEY).toString(), r->childCount() <= 8));
            for (int k = 0; k < r->childCount(); ++k) openPython(r->child(k));
        };
        for (auto row : pythonRows) openPython(row);
    }
    // Where the user has to write -- a placeholder -- nothing is closed: every row that holds one is open (what was chosen about it is forgotten,
    // so that it does not close again once the placeholder is filled in)
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        if ((*i)->data(COL_NAME, ROLE_TYPE).toString() != "hole") continue;
        for (auto p = (*i)->parent(); p; p = p->parent())
        {
            p->setExpanded(true);
            m_expandState.remove(p->data(COL_NAME, ROLE_KEY).toString());
        }
    }
    // Nor is a row closed where the user is writing -- the text cursor is in the lines its fold would hide (a row nobody has chosen about: it
    // closes with the first tree after the cursor has left)
    if (m_writingIn && textMatchesScene())
    {
        for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
        {
            QTreeWidgetItem* row = *i;
            if (row->childCount() == 0 || row->isExpanded()) continue;
            const int line = foldLineOf(row);
            if (line >= 0 && !m_expandState.contains(row->data(COL_NAME, ROLE_KEY).toString()) && m_writingIn(line)) row->setExpanded(true);
        }
    }
    applyShowOnly();
    // A row with nothing in the columns of the buttons -- an argument, a placeholder, a property, the render settings -- is as wide as the whole row:
    // its name stays in the name column otherwise, which is only what is left of the panel after the room for the buttons that the row does
    // not have (about 120 pixels of 270), and the middle of every "name = value" was cut out of it.  A row with a button, an icon or a widget in
    // another column keeps its columns
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        bool bare = true;
        for (int c = COL_NAME + 1; c <= COL_DOT && bare; ++c)
            bare = row->icon(c).isNull() && row->text(c).isEmpty() && !m_tree->itemWidget(row, c);
        if (bare) row->setFirstColumnSpanned(true);
    }
    fitButtonColumns(m_tree);

    // Footer notes: analysis problems, truncated huge scripts
    QString note;
    if (m_scene.contains("error"))
    {
        note = T("Model tree unavailable: %1").arg(m_scene["error"].toString());
    }
    else if (m_scene["truncated"].toInt() > 0)
    {
        note = T("%1 more intermediate shapes not listed").arg(m_scene["truncated"].toInt());
    }
    else if (items.isEmpty())
    {
        note = T("No shapes yet");
    }
    if (m_isolated && note.isEmpty())
    {
        note = T("Isolated: %1. Press I to show everything again.").arg(m_isolatedName);
    }
    bool waitingNote = false;
    {
        // Placeholders (`...`): the script stops before the first statement that has one.  Said whenever there is one, whoever put it
        // there (the tree, when a model was taken out of a call that needs it; the completion; the script's writer), and how to fill it
        QStringList links;
        int total = 0;
        for (const auto v : items)
        {
            const auto it = v.toObject();
            if (!it["hole"].toBool()) continue;
            for (const auto hv : it["holes"].toArray())
            {
                const auto h = hv.toObject();
                const auto span = h["span"].toArray();
                ++total;
                if (span.size() < 2 || links.size() >= 6) continue;
                const QString param = h["param"].toString();
                const QString label = it["var"].toString() + (param.isEmpty() ? QString() : " " + QString(QChar(0x00b7)) + " " + param);
                links << QString("<a href=\"hole:%1:%2\" style=\"text-decoration:none\"><span style=\"color:#f0a040\">%3</span></a>")
                             .arg(span[0].toInt() - 1).arg(span[1].toInt()).arg(label.toHtmlEscaped());
            }
        }
        if (total > 0)
        {
            // (amber, not red: it is no error, it is what has to be done for the script to run -- and it is done in the code editor)
            note = "<span style=\"color:#f0a040; font-weight:bold\">" + T("To run the script, fill in in the code editor:").toHtmlEscaped() + "</span><br>" +
                   links.join("<br>") + (total > links.size() ? "<br>" + QString(QChar(0x2026)) : QString());
        }
        waitingNote = total > 0;
    }
    // (the script has an error: the note says what, in red, and the rows are the last that worked)
    if (!m_errorText.isEmpty()) note = errorNote();
    setErrorStyle(m_note, !m_errorText.isEmpty());
    setWaitingStyle(m_note, waitingNote && m_errorText.isEmpty());
    m_note->setText(note);

    phase("expansion");
    // The selection comes back: every row that was selected, the current one as it was
    if (restore.isEmpty() && toSelect) restore << toSelect;
    for (auto r : restore) m_tree->setCurrentItem(r, 0, QItemSelectionModel::Select | QItemSelectionModel::Rows);
    if (toSelect) m_tree->setCurrentItem(toSelect, 0, QItemSelectionModel::NoUpdate);
    QStringList order;
    for (const QString& k : m_selectOrder)
    {
        for (auto r : restore) if (r->data(COL_NAME, ROLE_KEY).toString() == k) { order << k; break; }
    }
    for (auto r : restore)
    {
        const QString k = r->data(COL_NAME, ROLE_KEY).toString();
        if (!order.contains(k)) order << k;
    }
    m_selectOrder = order;
    phase("selection");
    m_rebuilding = false;
    // The tree is where it was.  The range of the scroll bar is only known once the rows have been laid out (done lazily, after
    // this function), and a value put into the bar before that is cut down to the old range: the tree jumped to the top
    // whenever its rows changed under it (the I key writes a line for each model, and the tree is built again).  So the layout
    // is done now, the value put back, the panel resized to its rows (which can change the range again), and once more when
    // the event loop has laid the rest out
    auto putScrollBack = [this, scroll] {
        if (auto bar = m_tree->verticalScrollBar()) bar->setValue(scroll);
    };
    m_tree->doItemsLayout();
    putScrollBack();
    phase("layout1");
    setCollapsed(m_collapsed);
    phase("collapse");
    m_tree->doItemsLayout();
    putScrollBack();
    phase("layout2");
    if (scroll > 0)
    {
        // (only if something put it back to the top meanwhile: a scroll the user or a selection makes after this stays)
        QTimer::singleShot(0, this, [this, scroll] {
            auto bar = m_tree->verticalScrollBar();
            if (bar && bar->value() == 0 && !m_rebuilding) bar->setValue(scroll);
        });
    }
    {
        QString holeKey;
        for (QTreeWidgetItemIterator i(m_tree); *i && holeKey.isEmpty(); ++i)
            if ((*i)->data(COL_NAME, ROLE_TYPE).toString() == "hole") holeKey = (*i)->data(COL_NAME, ROLE_KEY).toString();
        if (!holeKey.isEmpty())
        {
            auto bringIn = [this, holeKey] {
                for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
                {
                    if ((*i)->data(COL_NAME, ROLE_TYPE).toString() != "hole" || (*i)->data(COL_NAME, ROLE_KEY).toString() != holeKey) continue;
                    m_tree->scrollToItem(*i, QAbstractItemView::EnsureVisible);
                    break;
                }
            };
            bringIn();
            QTimer::singleShot(0, this, bringIn);               // (and once the rows have been laid out: the range of the scroll bar is known then)
        }
    }
    if (!nameKey.isEmpty())
    {
        for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
        {
            const QString rowName = (*i)->data(COL_NAME, ROLE_TYPE).toString() == "section"
                ? "section@" + QString::number((*i)->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt())
                : (*i)->data(COL_NAME, ROLE_KEY).toString();
            if (rowName != nameKey || !((*i)->flags() & Qt::ItemIsEditable)) continue;
            if (m_tree->currentItem() != *i) m_tree->setCurrentItem(*i);
            m_tree->editItem(*i, COL_NAME);
            if (auto e = qobject_cast<QLineEdit*>(typingWidget()))
            {
                e->setText(nameText);
                e->setCursorPosition(nameCursor);
                if (nameSelLength > 0) e->setSelection(nameSelStart, nameSelLength);
            }
            break;
        }
    }
    applyFolds();
    // A section that was just written (a click on a gap between two rows): its name is typed in at once
    if (m_startSectionRename >= 0)
    {
        QTreeWidgetItem* found = nullptr;
        for (auto r : sectionRows)
        {
            if (r->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt() - 1 == m_startSectionRename) found = r;
        }
        if (found)
        {
            m_startSectionRename = -1;
            m_tree->setCurrentItem(found);
            m_tree->scrollToItem(found);
            m_tree->editItem(found, COL_NAME);
        }
        else if (++m_startSectionTries > 12)
        {
            m_startSectionRename = -1;
        }
    }
}

////////////////////////////////////////////////////////////////////////////////

QList<int> ScenePanel::linesOf(const QJsonObject& it) const
{
    QList<int> out;
    if (it.contains("display_line"))
    {
        out << it["display_line"].toInt() - 1;
    }
    // A parts list import: the display lines of its part variables
    if (it["kind"].toString() == "import" && it.contains("list_var"))
    {
        const int line = it["line"].toInt();
        for (const auto v : m_scene["items"].toArray())
        {
            const auto o = v.toObject();
            if (o["part_of"].toInt() == line && o.contains("display_line"))
            {
                out << o["display_line"].toInt() - 1;
            }
        }
    }
    return out;
}

QString ScenePanel::lineText(int line0) const
{
    const QStringList lines = m_source ? m_source().split('\n') : QStringList();
    return (line0 >= 0 && line0 < lines.size()) ? lines[line0] : QString();
}

bool ScenePanel::lineIs(int line0, const QString& var, const QString& kind) const
{
    const QString text = lineText(line0);
    if (lineMatches(text, var, kind)) return true;
    QString says;
    if (kind == "display") says = T("the line that shows %1").arg(var);
    else if (kind == "hidden") says = T("the line that hides %1 (# hidden: %1)").arg(var);
    else if (kind == "definition") says = T("a statement of %1").arg(var);
    else says = T("the line %1 = %2(%1, ...)").arg(var, kind);
    m_lineMismatch = T("line %1 of the script is `%2`, and the rows say it is %3").arg(line0 + 1).arg(text.trimmed().left(70)).arg(says);
    return false;
}

bool ScenePanel::lineIsExpression(int line0, const QJsonObject& it) const
{
    // (a displayed expression has no name: its row has the first characters of the statement; hidden, the line has `# hidden: ` before it)
    static const QRegularExpression hiddenRe(R"(^(\s*)(?:#\s*hidden:\s?)+)");
    QString text = lineText(line0);
    text.replace(hiddenRe, "\\1");
    if (beginAlike(text, it["text"].toString())) return true;
    m_lineMismatch = T("line %1 of the script is `%2`, and the rows say it is the expression `%3`").arg(line0 + 1)
                         .arg(lineText(line0).trimmed().left(70)).arg(it["text"].toString().left(40));
    return false;
}

void ScenePanel::refuseOutOfDate()
{
    notify(T("Nothing was written: the rows of the tree are of an older text than the script (%1), and an edit made "
           "from them would have changed the wrong line. The script is being run again to bring the rows up to date: click again then.")
               .arg(m_lineMismatch));
    // (the run that brings the rows up to date clears the line under the tree: what happened is said again when it is done)
    m_refusedNote = T("Your last click wrote nothing: the rows were of an older text than the script (%1). They are up to "
                    "date now: click again.").arg(m_lineMismatch);
    m_lineMismatch.clear();
    emit(rerunRequested());
}

QString ScenePanel::uniqueName(const QString& base) const
{
    const QString src = m_source ? m_source() : QString();
    QString name = base;
    int n = 2;
    while (QRegularExpression("\\b" + QRegularExpression::escape(name) + "\\b").match(src).hasMatch())
    {
        name = base + "_" + QString::number(n++);
    }
    return name;
}

void ScenePanel::addImportIfMissing(QList<TextEdit>& edits, const QString& name,
                                    const QString& module) const
{
    const QString src = m_source ? m_source() : QString();
    const QRegularExpression has(
        "^\\s*from\\s+fieldes(\\.stdlib(\\." + module + ")?)?\\s+import\\s+(\\*|.*\\b" + name + "\\b)",
        QRegularExpression::MultilineOption);
    if (has.match(src).hasMatch())
    {
        return;
    }
    // After the last top-level import line (or at the top)
    const QStringList lines = src.split('\n');
    int after = -1;
    for (int i=0; i < lines.size(); ++i)
    {
        if (lines[i].startsWith("import ") || lines[i].startsWith("from "))
        {
            after = i;
        }
    }
    const QString stmt = "from fieldes.stdlib." + module + " import " + name;
    if (after >= 0)
    {
        edits << TextEdit{after, int(lines[after].size()), after, int(lines[after].size()),
                          "\n" + stmt};
    }
    else
    {
        edits << TextEdit{0, 0, 0, 0, stmt + "\n"};
    }
}

QJsonObject ScenePanel::itemForVar(const QString& var) const
{
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["var"].toString() == var && o["kind"].toString() != "import") return o;
    }
    return QJsonObject();
}

bool ScenePanel::visibilityEdit(const QJsonObject& it, bool show, QList<TextEdit>& edits) const
{
    static const QRegularExpression hiddenRe(R"(^(\s*)(?:#\s*hidden:\s?)+)");
    const bool visible = it["visible"].toBool();
    if (visible == show) return false;
    if (it.contains("var"))
    {
        if (!show && it.contains("display_line"))
        {
            const int L = it["display_line"].toInt() - 1;
            const QString t = lineText(L);
            if (!hiddenRe.match(t).hasMatch())
            {
                // (the line is checked to be the line that shows the model: m_lineMismatch says when it is not, and the caller writes nothing)
                if (!lineIs(L, it["var"].toString(), "display")) return false;
                const QString name = it["var"].toString();
                for (TextEdit& e : edits)
                {
                    if (e.line0 != L || e.line1 != L) continue;
                    QStringList parts = e.text.split('\n');
                    if (!namesShown(parts[0]).contains(name) && parts[0].trimmed() != name) continue;
                    parts[0] = hiddenText(parts[0], name, indentOf(parts[0]));
                    e.text = parts.join('\n');
                    return true;
                }
                edits << TextEdit{L, 0, L, int(t.size()), hiddenText(t, name, indentOf(t))};
            }
        }
        else if (show && it.contains("hidden_line"))
        {
            const int L = it["hidden_line"].toInt() - 1;
            if (!lineIs(L, it["var"].toString(), "hidden")) return false;
            const QString t = lineText(L);
            QString shown = t;
            shown.replace(hiddenRe, "\\1");
            edits << TextEdit{L, 0, L, int(t.size()), shown};
        }
        else if (show)
        {
            const int L = it["end_line"].toInt() - 1;
            if (!lineIs(it["line"].toInt() - 1, it["var"].toString(), "definition")) return false;
            const QString t = lineText(L);
            edits << TextEdit{L, int(t.size()), L, int(t.size()), "\n" + indentOf(t) + it["var"].toString()};
        }
        return true;
    }
    if (it["kind"].toString() == "display")
    {
        const int a = it["line"].toInt() - 1, b = it["end_line"].toInt() - 1;
        if (!lineIsExpression(a, it)) return false;
        for (int L = a; L <= b; ++L)
        {
            const QString t = lineText(L);
            QString n = t;
            if (!show) { if (!hiddenRe.match(t).hasMatch()) n = "# hidden: " + t; }
            else n.replace(hiddenRe, "\\1");
            edits << TextEdit{L, 0, L, int(t.size()), n};
        }
        return true;
    }
    return false;
}

// The points a profile (or a line) is made of that nothing else uses: they were made for it, they go with it when it is deleted (see deleteSelected), and they are shown and hidden
// with it -- a point of a hidden shape that stayed in the view would be a dot with nothing to do.  A point that anything else still names stays as it is
QList<QJsonObject> ScenePanel::ownedPointsOf(const QJsonObject& owner) const
{
    QList<QJsonObject> out;
    const QString callee = owner["callee"].toString();
    if (callee != "profile" && callee != "polyline" && callee != "spline" && callee != "morph_polyhedron" && callee != "morph_body") return out;
    QSet<QString> seen;
    QList<QPair<QString, QJsonObject>> candidates;
    for (const QString& name : directInputs(owner))
    {
        const QJsonObject p = itemForVar(name);
        // (a point whose statement failed to run has no type, but it is still `point(...)`)
        if (p.isEmpty() || (p["type"].toString() != "point" && p["callee"].toString() != "point") || seen.contains(keyOf(p))) continue;
        seen << keyOf(p);
        candidates << qMakePair(name, p);
    }
    QSet<QString> going;
    for (bool changed = true; changed; )
    {
        changed = false;
        for (const auto& cand : candidates)
        {
            if (going.contains(keyOf(cand.second))) continue;
            bool used = false;
            for (const auto v : m_scene["items"].toArray())
            {
                const auto c = v.toObject();
                if (keyOf(c) == keyOf(owner) || keyOf(c) == keyOf(cand.second) || going.contains(keyOf(c))) continue;
                for (const auto iv : c["inputs"].toArray()) used = used || iv.toObject()["name"].toString() == cand.first;
            }
            if (used) continue;
            going << keyOf(cand.second);
            changed = true;
        }
    }
    for (const auto& cand : candidates)
        if (going.contains(keyOf(cand.second))) out << cand.second;
    return out;
}

void ScenePanel::addPointsVisibility(const QJsonObject& owner, bool show, QList<TextEdit>& edits, QList<QJsonObject>* changed) const
{
    for (const QJsonObject& p : ownedPointsOf(owner))
    {
        QList<TextEdit> more;
        if (!visibilityEdit(p, show, more)) continue;
        bool added = false;
        for (const TextEdit& e : more)
        {
            bool taken = false;
            for (const TextEdit& have : edits) taken = taken || (have.line0 == e.line0 && have.line1 == e.line1);
            if (taken) continue;
            edits << e;
            added = true;
        }
        if (added && changed) *changed << p;
    }
}

void ScenePanel::showOtherPart(const QJsonObject& imp, int part)
{
    // "x = import_model(P)[i]..." can show only part i: split it into
    // "name = import_model(P)" and "x = name[i]...", then add the part
    const auto c = imp["call"].toArray();
    if (c.size() != 4) return;
    const QString callText = spanText(c);
    QString base = imp["label"].toString().section('.', 0, 0).toLower();
    base.replace(QRegularExpression("[^a-z0-9_]+"), "_");
    base.remove(QRegularExpression("^_+|_+$"));
    if (base.isEmpty() || base[0].isDigit()) base = "parts_" + base;
    const QString name = uniqueName(base);
    const QString shown = uniqueName(name + "_" + QString::number(part));

    const int a = imp["line"].toInt() - 1, b = imp["end_line"].toInt() - 1;
    const QString first = lineText(a), last = lineText(b);
    const QString indent = indentOf(first);
    QList<TextEdit> edits;
    edits << TextEdit{b, int(last.size()), b, int(last.size()),
                      QString("\n%1%2 = %3[%4][0]\n%1%2").arg(indent, shown, name).arg(part)};
    edits << TextEdit{c[0].toInt() - 1, c[1].toInt(), c[2].toInt() - 1, c[3].toInt(), name};
    edits << TextEdit{a, 0, a, 0, indent + name + " = " + callText + "\n"};
    emit(editScript(edits, "Show part " + QString::number(part)));
}

bool ScenePanel::sceneIsStale() const
{
    // The rows know the lines of the script as they were when it ran.  When the text has changed since (an edit of the script that is
    // still running, or one that a click of the tree has made and whose run is not done), an edit made from those lines lands on
    // other lines: a definition commented out, a line of the lock deleted that is another's
    if (!m_source) return false;
    // The rows are made again a moment from now (after an edit that the tree followed): the ones that are there are the old ones
    if (m_rebuildPending) return true;
    // A prediction is of the text that the edit gave: while the script is as the edit left it, the lines of the rows fit it (a key typed
    // in the editor since makes them wrong again)
    if (m_predicted) return md5Hex(m_source()) != m_predictedMd5;
    if (m_sceneClock.isValid() && m_sceneClock.elapsed() > 120000) return false;     // (no scene has come for two minutes: not waited for)
    const QString md5 = m_scene["source_md5"].toString();
    if (md5.isEmpty()) return false;
    return QCryptographicHash::hash(m_source().toUtf8(), QCryptographicHash::Md5).toHex() != md5.toLatin1();
}

bool ScenePanel::deferEdit(std::function<void()> again, const QString& what)
{
    if (!sceneIsStale()) return false;
    if (m_textUnreadable)
    {
        // (no tree is going to be read from this text: the one shown is of the last text that could be read)
        notify(T("The script has an error that stops it from being read, so the rows are those of the last text that could be read and "
                 "no longer fit it: %1 cannot be done from them. Fix the error first.").arg(what));
        return true;
    }
    m_deferred << again;
    notify(T("The model tree is still reading the text: %1 follows in a moment.").arg(what));
    return true;
}

bool ScenePanel::deferItems(const QList<QJsonObject>& items, const QString& what,
                            std::function<void(const QList<QJsonObject>&)> again)
{
    for (const auto& it : items)
    {
        if (!it.contains("var") && !it.contains("list_var")) return false;       // (an expression has no name to find it again by)
    }
    if (!sceneIsStale()) return false;
    QStringList keys;
    for (const auto& it : items) keys << keyOf(it);
    return deferEdit([this, keys, again] {
        QList<QJsonObject> fresh;
        for (const QString& k : keys)
        {
            const QJsonObject o = itemByKey(k);
            if (!o.isEmpty()) fresh << o;
        }
        if (!fresh.isEmpty()) again(fresh);
    }, what);
}

void ScenePanel::runDeferred()
{
    // (one at a time: what it edits makes the scene out of date again, and the next waits for the run that answers it)
    if (m_deferred.isEmpty() || sceneIsStale()) return;
    const auto next = m_deferred.takeFirst();
    QTimer::singleShot(0, this, next);
}

QVector<int> ScenePanel::originAfter(const QStringList& before, const QList<TextEdit>& edits, const QStringList& after) const
{
    // The text is its lines joined by newlines: every edit is a range of characters replaced by a text.  A line is the same line
    // afterwards when its first character is where a line begins afterwards -- a line that is replaced from its first character on
    // stays that line, a line that is deleted from its first character on is gone, and a line before which text is put is pushed down
    // by the lines of that text (what is put in front of it on its own line does not make it another line)
    const int n = before.size(), m = after.size();
    if (n == 0 || m == 0) return QVector<int>();
    QVector<int> start(n + 1);
    int off = 0;
    for (int i = 0; i < n; ++i)
    {
        start[i] = off;
        off += before[i].size() + 1;
    }
    start[n] = off;
    const int end = off - 1;                                        // (the text's length)
    auto at = [&](int line, int col) {
        if (line < 0) return 0;
        if (line >= n) return end;
        return start[line] + std::min(std::max(col, 0), int(before[line].size()));
    };
    struct Span { int a, b, len, lastNewline; };
    QList<Span> spans;
    int expected = end;
    for (const auto& e : edits)
    {
        const Span s{at(e.line0, e.col0), at(e.line1, e.col1), int(e.text.size()), int(e.text.lastIndexOf('\n'))};
        if (s.b < s.a) return QVector<int>();
        spans << s;
        expected += s.len - (s.b - s.a);
    }
    std::stable_sort(spans.begin(), spans.end(), [](const Span& x, const Span& y) { return x.a != y.a ? x.a < y.a : x.b < y.b; });
    for (int k = 1; k < spans.size(); ++k)
    {
        if (spans[k].a < spans[k - 1].b) return QVector<int>();            // (edits that overlap)
    }
    // Where each line of the new text begins; the new text must be what these edits make of the old one (its length at least)
    QHash<int, int> lineAt;
    off = 0;
    for (int i = 0; i < m; ++i)
    {
        lineAt.insert(off, i);
        off += after[i].size() + 1;
    }
    if (off - 1 != expected) return QVector<int>();
    QVector<int> origin(m, -1);
    for (int i = 0; i < n; ++i)
    {
        const int p = start[i];
        int delta = 0;
        bool gone = false;
        for (const auto& s : spans)
        {
            if (p < s.a) break;
            if (s.a == s.b)
            {
                delta += (p == s.a) ? s.lastNewline + 1 : s.len;
                continue;
            }
            if (p == s.a)
            {
                gone = s.len == 0;
                break;
            }
            if (p < s.b)
            {
                gone = true;
                break;
            }
            delta += s.len - (s.b - s.a);
        }
        if (gone) continue;
        const auto found = lineAt.constFind(p + delta);
        if (found == lineAt.constEnd()) return QVector<int>();             // (a line that stays, and is not where a line begins: not these edits)
        if (origin[found.value()] >= 0) return QVector<int>();             // (two lines that cannot be told apart)
        origin[found.value()] = i;
    }
    // A line that no edit touched is the same text afterwards: if it is not, the edits are not what happened to the text
    for (int k = 0; k < m; ++k)
    {
        const int i = origin[k];
        if (i < 0) continue;
        const int lo = start[i], hi = start[i] + before[i].size();
        bool touched = false;
        for (const auto& s : spans)
        {
            if (s.a <= hi && s.b >= lo)
            {
                touched = true;
                break;
            }
        }
        if (!touched && before[i] != after[k]) return QVector<int>();
    }
    return origin;
}

bool ScenePanel::editFollowed(const QList<TextEdit>& edits, const QString& what,
                              const std::function<void(QJsonObject&, const QVector<int>&)>& patch, bool silent)
{
    if (!m_source)
    {
        if (silent) emit(editScriptSilent(edits, what));
        else emit(editScript(edits, what));
        return false;
    }
    // An edit that starts or ends before the first line is not one: the rows it was worked out from do not fit the script (the editor
    // would put it at the end of the text).  It is not written
    for (const auto& e : edits)
    {
        if (e.line0 < 0 || e.line1 < 0 || e.col0 < 0 || e.col1 < 0)
        {
            notify(T("The rows do not fit the script (a line they point at is not there): nothing was changed. Wait for the script to run."));
            return false;
        }
    }
    // (the rows must be of the text the edit is made from: the buttons ask deferItems before they work out the edit)
    const bool fits = !sceneIsStale();
    const QStringList before = m_source().split('\n');
    QElapsedTimer clock;
    clock.start();
    if (silent) emit(editScriptSilent(edits, what));
    else emit(editScript(edits, what));
    if (!fits) return false;
    const QStringList after = m_source().split('\n');
    if (after == before) return false;
    const QVector<int> origin = originAfter(before, edits, after);
    if (origin.isEmpty()) return false;                 // (not followed: the tree waits for the run, as an edit of the editor's does)
    QVector<int> newIndex(before.size(), -1);
    for (int k = 0; k < origin.size(); ++k)
    {
        if (origin[k] >= 0 && origin[k] < newIndex.size()) newIndex[origin[k]] = k;
    }
    QJsonObject scene = predictedScene(before.size(), after, origin, QList<ColShift>(), QStringList(), QHash<QString, int>());
    {
        // (an edit that took no line away takes no model away: a tree that lost some is not what the edit made)
        bool taken = false;
        for (int v : newIndex) taken = taken || v < 0;
        int was = 0, now = 0;
        for (const auto v : m_scene["items"].toArray()) was += v.toObject().contains("line") ? 1 : 0;
        for (const auto v : scene["items"].toArray()) now += v.toObject().contains("line") ? 1 : 0;
        if (!taken && was != now) return false;
    }
    if (const char* log = std::getenv("FIELDES_TREE_LOG"))
    {
        // (for the tests: what the edit was and what the tree made of it)
        if (FILE* f = std::fopen(log, "a"))
        {
            QString o;
            for (int k = 0; k < origin.size() && k < 40; ++k) o += QString::number(origin[k]) + " ";
            std::fprintf(f, "[tree] edit \"%s\": %d -> %d lines, origin %s\n", what.toUtf8().constData(), int(before.size()),
                         int(after.size()), o.toUtf8().constData());
            for (const auto& e : edits)
                std::fprintf(f, "[tree]   replace %d:%d - %d:%d by \"%s\"\n", e.line0, e.col0, e.line1, e.col1,
                             QString(e.text).replace('\n', "\\n").toUtf8().constData());
            std::fclose(f);
        }
    }
    patch(scene, newIndex);
    if (const char* log = std::getenv("FIELDES_TREE_LOG"))
    {
        if (FILE* f = std::fopen(log, "a"))
        {
            for (const auto v : scene["items"].toArray())
            {
                const auto o = v.toObject();
                if (!o.contains("var")) continue;
                std::fprintf(f, "[tree]   item %s line=%d display=%d hidden=%d visible=%d locked=%d cache_off=%d\n",
                             o["var"].toString().toUtf8().constData(), o["line"].toInt(), o["display_line"].toInt(), o["hidden_line"].toInt(),
                             o["visible"].toBool() ? 1 : 0, o["locked"].toObject()["line"].toInt(), o["cache_off"].toObject()["line"].toInt());
            }
            std::fclose(f);
        }
    }
    // The scene is the prediction from now on; the rows are made from it a moment later, not inside the click that is being handled
    // (the click's own row is deleted by that: the tree is still using it) -- until then an edit waits (sceneIsStale)
    m_scene = scene;
    m_predicted = true;
    m_predictedMd5 = md5Hex(m_source());
    m_predictClock.start();
    // The viewport's shapes are made on lines that this edit has moved: they are told, so that a shape that is clicked is the row it
    // is, and the row that is selected lights up its own shape, until the run has made new ones
    emit(sourceLinesMoved(newIndex));
    if (!m_rebuildPending)
    {
        m_rebuildPending = true;
        QTimer::singleShot(0, this, [this] {
            if (!m_rebuildPending) return;              // (a scene made the rows meanwhile)
            rebuild();
            updateMultiNote();
            lightSelected();      // (the shapes of the selected rows, by their lines as they are now)
            runDeferred();
        });
    }
    if (std::getenv("FIELDES_TREE_LOG"))
    {
        if (FILE* f = std::fopen(std::getenv("FIELDES_TREE_LOG"), "a"))
        {
            std::fprintf(f, "[tree] followed \"%s\": %lld ms to write and follow\n", what.toUtf8().constData(),
                         static_cast<long long>(clock.elapsed()));
            std::fclose(f);
        }
    }
    return true;
}

QString ScenePanel::sceneCachePath(const QString& md5) const
{
    const QByteArray env = qgetenv("FIELDES_SCENE_CACHE_DIR");
    const QString dir = !env.isEmpty() ? QString::fromLocal8Bit(env)
                                       : QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/scene-cache";
    return dir + "/" + md5 + "-" + sceneCacheStamp() + ".fdscene";
}

void ScenePanel::saveSceneCache(const QString& json, const QString& md5)
{
    const QString key = md5 + "|" + QString::fromLatin1(QCryptographicHash::hash(json.toUtf8(), QCryptographicHash::Md5).toHex());
    if (key == m_savedSceneKey) return;                 // (the same tree is kept already)
    m_savedSceneKey = key;
    const QString path = sceneCachePath(md5);
    // (a moment later, with the rows made: the tree does not wait for the disk)
    const QString stamp = sceneCacheStamp();          // (the program and the library of this run: the trees of another build are deleted below)
    QTimer::singleShot(250, this, [path, json, stamp] {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly)) return;
        f.write(qCompress(json.toUtf8(), 3));
        if (!f.commit()) return;
        // (the oldest trees go: sixty are kept)
        const auto files = QDir(QFileInfo(path).absolutePath()).entryInfoList(QStringList{"*.fdscene"}, QDir::Files, QDir::Time);
        // (a tree kept by another build is not shown anyway, see sceneCacheStamp: it goes at once, so that no build leaves its trees behind)
        for (const auto& old : files) if (!old.fileName().endsWith("-" + stamp + ".fdscene")) QFile::remove(old.absoluteFilePath());
        for (int i = 60; i < files.size(); ++i) QFile::remove(files[i].absoluteFilePath());
    });
}

void ScenePanel::showCached()
{
    // A script was opened: what was collapsed in it when it was last open comes back (and the code editor's folds follow with its tree)
    loadExpandState();
    if (!m_source || m_predicted || !m_scene["items"].toArray().isEmpty()) return;
    const QString text = m_source();
    if (text.trimmed().isEmpty()) return;
    const QString md5 = md5Hex(text);
    const QString path = sceneCachePath(md5);
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QByteArray json = qUncompress(f.readAll());
    f.close();
    const auto doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) return;
    const QJsonObject scene = doc.object();
    // (a tree of this very text, from a run that worked)
    if (scene["errored"].toBool() || scene["source_md5"].toString() != md5 || scene["items"].toArray().isEmpty()) return;
    {
        // (the newest are kept when the oldest go)
        QFile touch(path);
        if (touch.open(QIODevice::ReadWrite)) touch.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    }
    m_savedSceneKey = md5 + "|" + QString::fromLatin1(QCryptographicHash::hash(json, QCryptographicHash::Md5).toHex());
    if (m_support)
    {
        // (what the kept tree says its statements made is what the tree read from the text knows until a run says it again)
        QString ignored;
        m_support("seed_known", QString::fromUtf8(json), &ignored);
    }
    m_scene = scene;
    m_sceneClock.start();
    m_predicted = false;
    TypeIcons::setKinds(m_scene["kinds"].toObject());
    TypeIcons::setDomains(m_scene["domains"].toObject());
    ++m_generation;
    rebuild();
    updateMultiNote();
}

void ScenePanel::setVisibleAll(const QList<QJsonObject>& models, bool show)
{
    if (deferItems(models, T("showing or hiding them"), [this, show](const QList<QJsonObject>& f) { setVisibleAll(f, show); })) return;
    QList<TextEdit> edits;
    QStringList names;
    QList<QJsonObject> changed;
    m_lineMismatch.clear();
    for (const auto& m : models)
    {
        if (visibilityEdit(m, show, edits))
        {
            names << m["var"].toString();
            changed << m;
        }
    }
    // (the points a profile or a line is made of are shown and hidden with it: after the models, so that a point that is one of them is not written twice)
    for (const auto& m : models) addPointsVisibility(m, show, edits, &changed);
    // (a line that is not the one the rows say: nothing is written, not even for the models whose lines are right)
    if (!m_lineMismatch.isEmpty()) { refuseOutOfDate(); return; }
    if (edits.isEmpty()) return;
    m_prepareAgain = true;          // (a model that is shown now is made ready to be dragged once the script has run)
    editFollowed(edits, (show ? T("Show %1") : T("Hide %1")).arg(names.join(", ")),
                 [changed, show](QJsonObject& scene, const QVector<int>& moved) {
        for (const auto& item : changed)
        {
            const int line = moved.value(item["line"].toInt() - 1, -1) + 1;
            if (line > 0) patchAt(scene, line, item["var"].toString(), [show](QJsonObject& o) { patchVisible(o, show); });
        }
    });
}

void ScenePanel::toggleVisible(const QJsonObject& it)
{
    if (deferItems({it}, T("showing or hiding it"), [this](const QList<QJsonObject>& f) { toggleVisible(f[0]); })) return;
    QList<TextEdit> edits;
    static const QRegularExpression hiddenRe(R"(^(\s*)(?:#\s*hidden:\s?)+)");
    if (it.contains("var"))
    {
        const QString var = it["var"].toString();
        bool show = true;
        // (the line an edit is written on is checked to be the line the row says: see lineIs)
        if (it.contains("display_line"))
        {
            show = false;
            const int L = it["display_line"].toInt() - 1;
            const QString t = lineText(L);
            if (!hiddenRe.match(t).hasMatch())
            {
                if (!lineIs(L, var, "display")) { refuseOutOfDate(); return; }
                edits << TextEdit{L, 0, L, int(t.size()), hiddenText(t, var, indentOf(t))};
            }
        }
        else if (it.contains("hidden_line"))
        {
            const int L = it["hidden_line"].toInt() - 1;
            if (!lineIs(L, var, "hidden")) { refuseOutOfDate(); return; }
            const QString t = lineText(L);
            QString shown = t;
            shown.replace(hiddenRe, "\\1");
            edits << TextEdit{L, 0, L, int(t.size()), shown};
            m_prepareAgain = true;          // (a selected model that is shown now is made ready to be dragged once the script has run)
        }
        else
        {
            const int L = it["end_line"].toInt() - 1;
            // (the statement starts on its `line`; the last of its lines can be the end of a call)
            if (!lineIs(it["line"].toInt() - 1, var, "definition") || lineText(L).isNull()) { refuseOutOfDate(); return; }
            const QString t = lineText(L);
            edits << TextEdit{L, int(t.size()), L, int(t.size()), "\n" + var};
            m_prepareAgain = true;          // (a selected model that is shown now is made ready to be dragged once the script has run)
        }
        // (the points a profile or a line is made of are shown and hidden with it, as they are deleted with it)
        QList<QJsonObject> withIt{it};
        addPointsVisibility(it, show, edits, &withIt);
        if (edits.isEmpty()) return;
        if (!show && it.contains("display_line") && edits[0].text.contains('\n'))
        {
            emit(editScript(edits, "Hide " + var));
            return;
        }
        bool silent = false;
        if (m_fastVisible && withIt.size() == 1 && edits.size() == 1 && edits[0].line0 == edits[0].line1 && (it.contains("display_line") || it.contains("hidden_line")))
            silent = m_fastVisible(edits[0].line0, show);
        // The tree follows the edit at once (its eye, its dimmed name, every line under it), without waiting for the run
        const bool followed = editFollowed(edits, (show ? "Show " : "Hide ") + var, [withIt, show](QJsonObject& scene, const QVector<int>& moved) {
            for (const auto& item : withIt)
            {
                const int line = moved.value(item["line"].toInt() - 1, -1) + 1;
                if (line > 0) patchAt(scene, line, item["var"].toString(), [show](QJsonObject& o) { patchVisible(o, show); });
            }
        }, silent);
        // (an edit that the tree could not follow waits for a scene that only a run brings: with no run for the eye, the script is run, so that the rows are not left waiting for it)
        if (silent && !followed) emit(rerunRequested());
        return;
    }
    if (it["kind"].toString() == "display")
    {
        const int a = it["line"].toInt() - 1, b = it["end_line"].toInt() - 1;
        const bool visible = it["visible"].toBool();
        if (!lineIsExpression(a, it)) { refuseOutOfDate(); return; }
        for (int L = a; L <= b; ++L)
        {
            const QString t = lineText(L);
            QString n = t;
            if (visible) { if (!hiddenRe.match(t).hasMatch()) n = "# hidden: " + t; }
            else n.replace(hiddenRe, "\\1");
            edits << TextEdit{L, 0, L, int(t.size()), n};
        }
        emit(editScript(edits, visible ? "Hide expression" : "Show expression"));
    }
}

QJsonObject ScenePanel::gizmoTarget(const QJsonObject& imp, int part) const
{
    const auto parts = imp["parts"].toArray();
    if (part < 0 || part >= parts.size()) return QJsonObject();
    const auto p = parts[part].toObject();
    if (p.contains("var")) return itemForVar(p["var"].toString());
    // "x = import_model(P)[k]": the statement's own variable is the part
    if (imp.contains("var") && imp.contains("index") && imp["index"].toInt() == part &&
        !imp["failed"].toBool())
    {
        return imp;
    }
    return QJsonObject();
}

namespace {

// The gizmo's statement under a shape's definition (the numbers its arrows, rings and knobs drag; `mode` is when the gizmo is
// shown: 'click' (the default, not written), 'never' or 'always').  Laid out as the arguments of an operation are: one named argument to a
// line, so that each is read and changed where it stands.  The first line is not indented here (the caller puts `indent` before it)
// A linked copy of another model (`copy = instance(model)`): it is only moved and turned.  Known from what the statement calls as well as from what the run said
// of it: the copy is made ready to be dragged as soon as it is written, before a run has said anything
bool linkedModel(const QJsonObject& it)
{
    return (it["linked"].toBool() || it["callee"].toString() == "instance") && !it["symmetry_image"].toBool() && it["callee"].toString() != "symmetry_image";
}

bool copyHasNoScale(const QJsonObject& it)
{
    return linkedModel(it) && (it["type"].toString() == "profile" || it["type"].toString() == "curve");
}

// The image of another model (`image = symmetry_image(model, ...)`): it has no numbers of its own, it is the model's
bool symmetryImageModel(const QJsonObject& it)
{
    const QString callee = it["callee"].toString();
    return it["symmetry_image"].toBool() || callee == "symmetry_image" || callee == "symmetry_images";
}

// A symmetry (`mirror = symmetry_planes(...)`): its gizmo moves and turns it; it has no scale
bool symmetryModel(const QJsonObject& it)
{
    return it["type"].toString() == "symmetry";
}

// The text of a placement argument (fieldes.stdlib.placement) as the gizmo drags it: var() numbers, so that it is draggable.  Alpha is a plain number: it is typed
QString placementDefault(const QString& name)
{
    if (name == "position" || name == "rotation") return "(var(0), var(0), var(0))";
    if (name == "scale") return "(var(1), var(1), var(1))";
    return "1";
}

bool pointIsUsed(const QJsonArray& items, const QJsonObject& p)
{
    const QString var = p["var"].toString();
    if (var.isEmpty()) return false;
    for (const auto v : items)
    {
        const QJsonObject c = v.toObject();
        if (c["var"].toString() == var) continue;
        for (const auto iv : c["inputs"].toArray())
        {
            if (iv.toObject()["name"].toString() == var) return true;
        }
    }
    return false;
}

// The text of the position a model's gizmo starts from: its place in the world -- the position is GLOBAL, one for every model.  A model made in its own frame is at (0, 0, 0) while it has no position
// written; any other is where its parts put it (the middle of its box, which the rows of the tree carry as placement.place): (var(0), var(0), var(0)) written there would take it to the origin
QString positionDefault(const QJsonObject& it)
{
    const QJsonArray place = it["placement"].toObject()["place"].toArray();
    if (place.size() != 3) return QString();
    auto n = [&](int i) { return "var(" + QString::number(place[i].toDouble(), 'g', 8) + ")"; };
    return "(" + n(0) + ", " + n(1) + ", " + n(2) + ")";
}

QList<QPair<QString, QString>> gizmoArguments(bool scale, bool point = false, bool relevant = true, const QString& position = QString())
{
    QList<QPair<QString, QString>> out;
    out << qMakePair(QString("position"), position.isEmpty() ? placementDefault("position") : position);
    if (relevant) out << qMakePair(QString("rotation"), placementDefault("rotation"));
    if (scale && relevant) out << qMakePair(QString("scale"), placementDefault("scale"));
    out << qMakePair(QString("alpha"), placementDefault("alpha"));
    // (a point also has its influence, `point(..., influence=r)`: the number the ring of its gizmo drags -- see curves.Control)
    if (point && relevant) out << qMakePair(QString("influence"), QString("var(1)"));
    return out;
}

bool pointTakesInfluence(const QJsonObject& it)
{
    return it["type"].toString() == "point" && it["callee"].toString() == "point";
}

bool foundPointTakesInfluence(const QJsonObject& it)
{
    const QString c = it["callee"].toString();
    return it["type"].toString() == "point" && (c == "corner_at" || c == "edge_point_at" || c == "circle_center_at");
}

}   // anonymous namespace

QJsonObject ScenePanel::selectedTarget() const
{
    auto editable = [&](QTreeWidgetItem* row) -> QJsonObject {
        const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
        const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        if (type == "part") return gizmoTarget(it, row->data(COL_NAME, ROLE_PART).toInt());
        if (type != "item" || it["failed"].toBool() || it["reassigned"].toBool()) return QJsonObject();
        const QString kind = it["kind"].toString();
        if (kind == "display") return (it["can_name"].toBool() && it["visible"].toBool()) ? it : QJsonObject();
        return (it.contains("var") && kind != "failed") ? it : QJsonObject();
    };
    if (auto row = m_tree->currentItem())
    {
        const QJsonObject t = editable(row);
        if (!t.isEmpty()) return t;
    }
    // (nothing selected: the first model that can be edited)
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        const QJsonObject t = editable(*i);
        if (!t.isEmpty() && (*i)->data(COL_NAME, ROLE_TYPE).toString() == "item") return t;
    }
    return QJsonObject();
}

QList<QJsonObject> ScenePanel::editTargets() const
{
    // The selected models that can be edited by dragging, in the order they were selected; when none is, what
    // selectedTarget() falls back on
    auto editable = [](const QJsonObject& it) {
        if (it["failed"].toBool() || it["reassigned"].toBool() || (it["no_gizmo"].toBool() && !it["outline"].toBool())) return false;
        const QString kind = it["kind"].toString();
        if (kind == "display") return it["can_name"].toBool() && it["visible"].toBool();
        return it.contains("var") && kind != "failed";
    };
    QList<QJsonObject> out;
    QSet<QString> seen;
    for (const Model& m : selectedModels())
    {
        if (!editable(m.item) || seen.contains(keyOf(m.item))) continue;
        seen << keyOf(m.item);
        out << m.item;
    }
    return out;
}

void ScenePanel::clearSelection()
{
    // (nothing is selected: the keys that work on the selection have nothing to work on until a model is clicked)
    m_tree->clearSelection();
    m_tree->setCurrentItem(nullptr);
    m_selectedKey.clear();
    m_selectOrder.clear();
    emit(highlightLines({}));
}

void ScenePanel::toggleSelectedEdit()
{
    const auto targets = editTargets();
    if (targets.isEmpty()) { notify(T("Select a model first.")); return; }
    // The gizmo's mode goes round click -> never -> always.  Models that are all in one mode all go to the next; models
    // in different modes all go to click, where the round starts -- so a mixed selection is not turned model by model.
    // With several models selected this changes the mode each has when it is selected alone -- what the tree's buttons
    // show -- and nothing in the viewport: the models are in the multi-select state, moved by one shared gizmo
    const QString first = targets[0]["mode"].toString("click");
    bool same = true;
    for (const auto& t : targets) same = same && t["mode"].toString("click") == first;
    applyModes(targets, same ? nextModeName(first) : QString("click"));
}

void ScenePanel::toggleSelectedLock()
{
    const auto targets = editTargets();
    if (targets.isEmpty()) { notify(T("Select a model first.")); return; }
    // (not all locked: they are all locked; all locked: they are all unlocked)
    bool allLocked = true;
    for (const auto& t : targets) allLocked = allLocked && t.contains("locked");
    applyLock(targets, !allLocked);
}

void ScenePanel::toggleSelectedVisible()
{
    if (deferEdit([this] { toggleSelectedVisible(); }, T("showing or hiding the selected models"))) return;
    QList<Model> models;
    for (const Model& m : selectedModels())
    {
        // (a material, a lattice cell ...: nothing to show or hide)
        if (m.item.contains("displayable") && !m.item["displayable"].toBool()) continue;
        models << m;
    }
    if (models.isEmpty())
    {
        bool done = false;
        // (the rows themselves: an import row is no "model" of selectedModels() -- it has no variable of its own that the models are made of --, so the list was empty and the key said "select a model")
        for (QTreeWidgetItem* importRow : m_tree->selectedItems())
        {
            if (importRow->data(COL_NAME, ROLE_TYPE).toString() != "item") continue;
            const QJsonObject importItem = importRow->data(COL_NAME, ROLE_ITEM).toJsonObject();
            if (importItem["kind"].toString() != "import" || !importItem.contains("parts")) continue;
            const auto importParts = importItem["parts"].toArray();
            const int importCurrent = importItem.contains("index") ? importItem["index"].toInt() : -1;
            QList<bool> shownNow;
            bool any = false;
            for (int k = 0; k < importParts.size(); ++k)
            {
                const QJsonObject p = importParts[k].toObject();
                const QJsonObject boundPart = p.contains("var") ? itemForVar(p["var"].toString()) : QJsonObject();
                const bool shown = p["ok"].toBool() && (!boundPart.isEmpty() ? boundPart["visible"].toBool() : (k == importCurrent && importItem["visible"].toBool()));
                shownNow << shown;
                any = any || shown;
            }
            for (int k = 0; k < importParts.size(); ++k)
                if (importParts[k].toObject()["ok"].toBool() && shownNow[k] == any) { showPart(importItem, k, false); done = true; }          // (false: the selection stays on the import row, also for the part that is added after the run of the one before it -- measured in a window: the second part was deferred, set m_selectNew after the clear below and the second press hid one row only)
        }
        if (done) { m_selectNew.clear(); return; }
    }
    if (models.isEmpty()) { notify(T("Select a model that can be drawn first.")); return; }
    // (not all shown: they are all shown; all shown: they are all hidden)
    bool allShown = true;
    for (const Model& m : models) allShown = allShown && m.item["visible"].toBool();
    QList<TextEdit> edits;
    QStringList names;
    QList<QJsonObject> changed;
    bool followable = true;                     // (the tree follows models that are variables; an expression is the run's to say)
    m_lineMismatch.clear();
    for (const Model& m : models)
    {
        if (visibilityEdit(m.item, !allShown, edits))
        {
            names << (m.item.contains("var") ? m.item["var"].toString() : m.item["label"].toString());
            changed << m.item;
            followable = followable && m.item.contains("var");
        }
    }
    // (the points a profile or a line is made of are shown and hidden with it: after the models, so that a point that is one of them is not written twice)
    for (const Model& m : models) addPointsVisibility(m.item, !allShown, edits, &changed);
    // (a line that is not the one the rows say: nothing is written, not even for the models whose lines are right)
    if (!m_lineMismatch.isEmpty()) { refuseOutOfDate(); return; }
    if (edits.isEmpty()) return;
    m_prepareAgain = true;          // (a selected model that is shown now is made ready to be dragged once the script has run)
    const QString what = (allShown ? T("Hide %1") : T("Show %1")).arg(names.join(", "));
    if (!followable)
    {
        emit(editScript(edits, what));
        return;
    }
    const bool show = !allShown;
    editFollowed(edits, what, [changed, show](QJsonObject& scene, const QVector<int>& moved) {
        for (const auto& item : changed)
        {
            const int line = moved.value(item["line"].toInt() - 1, -1) + 1;
            if (line > 0) patchAt(scene, line, item["var"].toString(), [show](QJsonObject& o) { patchVisible(o, show); });
        }
    });
}

QList<QTreeWidgetItem*> ScenePanel::rowsOfKeys(const QStringList& keys) const
{
    QList<QTreeWidgetItem*> out;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        const QString key = (*i)->data(COL_NAME, ROLE_KEY).toString();
        if (!key.isEmpty() && keys.contains(key)) out << *i;
    }
    return out;
}

void ScenePanel::applyEyes(const QList<QTreeWidgetItem*>& rows, const QList<bool>& shows)
{
    if (sceneIsStale())
    {
        QStringList keys;
        for (QTreeWidgetItem* r : rows) keys << r->data(COL_NAME, ROLE_KEY).toString();
        if (deferEdit([this, keys, shows] {
                // (the rows are found again by their keys, each with the state that was meant for it)
                const QList<QTreeWidgetItem*> now = rowsOfKeys(keys);
                QList<bool> states;
                for (QTreeWidgetItem* r : now) states << shows.value(keys.indexOf(r->data(COL_NAME, ROLE_KEY).toString()), true);
                applyEyes(now, states);
            }, T("showing or hiding the models"))) return;
    }
    QList<QJsonObject> plain;
    QList<bool> plainShow;
    QList<QTreeWidgetItem*> own;
    QList<bool> ownShow;
    for (int i = 0; i < rows.size(); ++i)
    {
        QTreeWidgetItem* r = rows[i];
        const bool show = shows.value(i, true);
        const QString type = r->data(COL_NAME, ROLE_TYPE).toString();
        const QJsonObject it = r->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const bool ownEye = type != "item" || it["kind"].toString() == "import";
        if (ownEye || it.isEmpty())
        {
            own << r;
            ownShow << show;
        }
        else if (it["visible"].toBool() != show)
        {
            plain << it;
            plainShow << show;
        }
    }
    for (int i = 0; i < own.size(); ++i)
    {
        QTreeWidgetItem* r = own[i];
        // (the drag showed the new state on this eye already: the click flips it, so it is put back first)
        const bool current = !ownShow[i];
        r->setData(COL_EYE, Qt::UserRole, current);
        r->setIcon(COL_EYE, eyeIcon(current));
        m_clickMods = Qt::NoModifier;
        onItemClicked(r, COL_EYE);
    }
    if (plain.isEmpty()) return;
    QList<TextEdit> edits;
    QStringList shownNames, hiddenNames;
    QList<QJsonObject> changed;
    QList<bool> changedShow;
    bool followable = true;
    m_lineMismatch.clear();
    for (int i = 0; i < plain.size(); ++i)
    {
        const QJsonObject& item = plain[i];
        if (visibilityEdit(item, plainShow[i], edits))
        {
            (plainShow[i] ? shownNames : hiddenNames) << (item.contains("var") ? item["var"].toString() : item["label"].toString());
            changed << item;
            changedShow << plainShow[i];
            followable = followable && item.contains("var");
        }
    }
    for (int i = 0; i < plain.size(); ++i)
    {
        addPointsVisibility(plain[i], plainShow[i], edits, &changed);
        while (changedShow.size() < changed.size()) changedShow << plainShow[i];       // (the points that a model carries go with the state of the model)
    }
    if (!m_lineMismatch.isEmpty()) { refuseOutOfDate(); return; }
    if (edits.isEmpty()) return;
    m_prepareAgain = true;
    QStringList parts;
    if (!shownNames.isEmpty()) parts << T("Show %1").arg(shownNames.join(", "));
    if (!hiddenNames.isEmpty()) parts << T("Hide %1").arg(hiddenNames.join(", "));
    const QString what = parts.join("; ");
    if (!followable)
    {
        emit(editScript(edits, what));
        return;
    }
    editFollowed(edits, what, [changed, changedShow](QJsonObject& scene, const QVector<int>& moved) {
        for (int i = 0; i < changed.size(); ++i)
        {
            const auto& item = changed[i];
            const bool show = changedShow.value(i, true);
            const int line = moved.value(item["line"].toInt() - 1, -1) + 1;
            if (line > 0) patchAt(scene, line, item["var"].toString(), [show](QJsonObject& o) { patchVisible(o, show); });
        }
    });
}

void ScenePanel::toggleSelectedCache()
{
    // (the models the cache button is on)
    QList<QJsonObject> targets;
    for (const Model& m : selectedModels())
    {
        const auto& it = m.item;
        const QString kind = it["kind"].toString();
        if (it["failed"].toBool()) continue;
        if ((it.contains("var") && kind != "display" && !it["reassigned"].toBool()) ||
            (kind == "display" && it["can_name"].toBool() && it["visible"].toBool()))
            targets << it;
    }
    if (targets.isEmpty()) { notify(T("Select a model first.")); return; }
    // (not all cached: they are all cached; all cached: the cache is off for all of them)
    bool allOn = true;
    for (const auto& t : targets) allOn = allOn && !t.contains("cache_off");
    applyCache(targets, !allOn);
}

void ScenePanel::toggleEditMode(const QJsonObject& target)
{
    setMode(target, nextMode(target));
}

void ScenePanel::toggleLock(const QJsonObject& target)
{
    if (!target.isEmpty()) applyLock({target}, !target.contains("locked"));
}

QString ScenePanel::headerText() const
{
    return QString(QChar(m_collapsed ? 0x25b8 : 0x25be)) + "  " + T("Model tree") +
           (m_errorText.isEmpty() ? QString() : QString("   !  ") + T("error"));
}

QString ScenePanel::errorNote() const
{
    // (no warning sign character: U+26A0 in the interface font corrupted the heap at exit, see View::drawErrorBanner; the card is red, and it says what it is)
    return (m_errorLine >= 0 ? T("Line %1: ").arg(m_errorLine + 1) : QString()) + m_errorText;
}

void ScenePanel::setErrorStyle(QWidget* w, bool on)
{
    if (w->property("error").toBool() == on) return;
    w->setProperty("error", on);
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

void ScenePanel::setWaitingStyle(QWidget* w, bool on)
{
    if (w->property("waiting").toBool() == on) return;
    w->setProperty("waiting", on);
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

void ScenePanel::setError(const QString& text, int line0)
{
    m_errorText = text;
    m_errorLine = line0;
    const bool on = !text.isEmpty();
    setErrorStyle(this, on);
    setErrorStyle(m_header, on);
    setErrorStyle(m_note, on);
    m_header->setText(headerText());
    // (cleared: the next scene, which comes with the run that worked, writes the note again; shown: it is written now)
    m_note->setText(on ? errorNote() : QString());
    setCollapsed(m_collapsed);
}

void ScenePanel::notify(const QString& text)
{
    // (the line under the tree: it says what could not be done, until the next run of the script)
    setWaitingStyle(m_note, false);
    m_note->setText(text);
    setCollapsed(m_collapsed);
}

bool ScenePanel::nameThen(const QJsonObject& target, const QString& mode)
{
    // "sphere(3)" becomes "sphere_1 = sphere(3)" and a line "sphere_1" under it; the mode ("click", "never", "always",
    // "lock", "cache") is applied to the new variable once the script has run again
    const QString name = target["new_var"].toString();
    const auto span = target["span"].toArray();            // [line, column, end line, end column]
    if (name.isEmpty() || span.size() != 4 || !m_pending.var.isEmpty()) return false;   // (one at a time)
    const int a = span[0].toInt() - 1, b = span[2].toInt() - 1;
    // The text may have changed since the scene was made: the expression must still start there
    if (!beginAlike(lineText(a).mid(span[1].toInt()), target["label"].toString().section("...", 0, 0))) return false;
    const QString last = lineText(b);
    QList<TextEdit> edits;
    edits << TextEdit{a, span[1].toInt(), a, span[1].toInt(), name + " = "};
    edits << TextEdit{b, int(last.size()), b, int(last.size()), "\n" + name};
    m_pending = Pending{name, mode, 0};
    emit(editScript(edits, "Name " + name));
    return true;
}

void ScenePanel::setMode(const QJsonObject& target, const QString& next, bool quiet)
{
    if (!target.isEmpty()) applyModes({target}, next, quiet);
}

void ScenePanel::applyModes(const QList<QJsonObject>& targets, const QString& next, bool quiet)
{
    Q_UNUSED(quiet);
    if (next != "click" && next != "never" && next != "always") return;
    if (deferItems(targets, T("changing the gizmo mode"),
                   [this, next, quiet](const QList<QJsonObject>& f) { applyModes(f, next, quiet); })) return;
    if (targets.size() == 1 && targets[0]["kind"].toString() == "display")
    {
        nameThen(targets[0], next);
        return;
    }
    // When the gizmo is shown is the state of the button, not a line of the script: the program keeps it by the name of the model and tells the view (gizmoModeOfLine).  A model that has
    // no numbers for its gizmo yet is given them when the gizmo is to be shown
    QList<TextEdit> edits;
    QStringList names;
    QList<QJsonObject> changed;
    ModeImports imports;
    m_lineMismatch.clear();
    for (const auto& t : targets)
    {
        if (t["kind"].toString() == "display" || !t.contains("var")) continue;
        m_gizmoModes[t["var"].toString()] = next;
        changed << t;
        if (next != "never" && (!placementHasNumbers(t) || pointLacksInfluence(t)) && !t["no_gizmo"].toBool() && !t.contains("locked") && t["visible"].toBool() && !t["failed"].toBool() && !t["reassigned"].toBool())
        {
            if (placementEdits(t, gizmoArguments(!copyHasNoScale(t) && !symmetryModel(t), pointTakesInfluence(t), !pointTakesInfluence(t) || pointIsUsed(m_scene["items"].toArray(), t), positionDefault(atDrawnMiddle(t))), QStringList(), edits, imports)) names << t["var"].toString();
        }
    }
    if (changed.isEmpty()) return;
    // (a line that is not the one the rows say: nothing is written, not even for the models whose lines are right -- the modes are kept all the same)
    if (!m_lineMismatch.isEmpty()) { edits.clear(); refuseOutOfDate(); }
    if (imports.gizmo) addImportIfMissing(edits, "place", "placement");
    if (!edits.isEmpty()) emit(editScript(edits, "Gizmo of " + names.join(", ") + ": " + next));
    // The buttons say the new mode at once, and the rows know it for the next click
    auto sameModel = [&](const QJsonObject& a, const QJsonObject& b) {
        return a["var"].toString() == b["var"].toString() && a["line"].toInt() == b["line"].toInt();
    };
    QJsonArray items = m_scene["items"].toArray();
    for (int i = 0; i < items.size(); ++i)
    {
        QJsonObject o = items[i].toObject();
        for (const auto& t : changed)
        {
            if (!sameModel(o, t)) continue;
            o["mode"] = next;
            o["mode_explicit"] = true;
            items[i] = o;
            break;
        }
    }
    m_scene["items"] = items;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        if (row->icon(COL_GIZMO).isNull()) continue;
        QJsonObject model = modelOfRow(row);
        if (model.isEmpty()) continue;
        for (const auto& t : changed)
        {
            if (!sameModel(model, t)) continue;
            model["mode"] = next;
            setModeButton(row, model);
            if (row->data(COL_NAME, ROLE_TYPE).toString() == "item") row->setData(COL_NAME, ROLE_ITEM, model);
            break;
        }
    }
    announceGizmoModes();
}

void ScenePanel::applyLock(const QList<QJsonObject>& targets, bool lock)
{
    if (deferItems(targets, lock ? "locking" : "unlocking", [this, lock](const QList<QJsonObject>& f) { applyLock(f, lock); })) return;
    if (targets.size() == 1 && targets[0]["kind"].toString() == "display")
    {
        // (an expression is named first, and locked once the script has run again)
        if (lock) nameThen(targets[0], "lock");
        return;
    }
    QList<TextEdit> edits;
    QStringList names;
    struct Done { QJsonObject t; int after; QString indent; };
    QList<Done> done;
    for (const auto& t : targets)
    {
        if (t["kind"].toString() == "display" || !t.contains("var")) continue;
        if (t.contains("locked") == lock) continue;             // (as asked already)
        const QString var = t["var"].toString();
        int placed = -1;
        QString indent;
        if (lock)
        {
            // (the line the new one goes under is the definition of the model, as the rows say)
            if (!lineIs(t["line"].toInt() - 1, var, "definition")) { refuseOutOfDate(); return; }
            // Under the definition, and under the numbers exposed for its surfaces, its handles and its cache
            int after = t["end_line"].toInt() - 1;
            for (const char* key : {"handles", "gizmo", "cache", "cache_off", "custom_resolution"})
            {
                if (t.contains(key)) after = std::max(after, t[key].toObject()["end_line"].toInt() - 1);
            }
            indent = indentOf(lineText(t["line"].toInt() - 1));
            const QString last = lineText(after);
            edits << TextEdit{after, int(last.size()), after, int(last.size()),
                              "\n" + indent + var + " = lock(" + var + ")"};
            placed = after;
        }
        else
        {
            const auto c = t["locked"].toObject();
            if (!lineIs(c["line"].toInt() - 1, var, "lock")) { refuseOutOfDate(); return; }
            edits << deleteLines(c["line"].toInt() - 1, c["end_line"].toInt() - 1);
        }
        done << Done{t, placed, indent};
        names << var;
    }
    if (edits.isEmpty()) return;
    if (lock) addImportIfMissing(edits, "lock", "handles");
    // (a model that was locked from the start -- an imported part -- has no gizmo line and no numbers for its surfaces yet: once it
    // is unlocked and the script has run, the selected ones are made ready to be dragged)
    else m_prepareAgain = true;
    // The tree follows the edit at once: the lock line is under the definition (or gone), every line under it has moved
    editFollowed(edits, QString(lock ? "Lock " : "Unlock ") + names.join(", "),
                 [done, lock](QJsonObject& scene, const QVector<int>& moved) {
        for (const auto& d : done)
        {
            const int line = moved.value(d.t["line"].toInt() - 1, -1) + 1;
            if (line <= 0) continue;
            const QString var = d.t["var"].toString();
            if (!lock)
            {
                patchAt(scene, line, var, [](QJsonObject& o) { o.remove("locked"); });
                continue;
            }
            const int placed = moved.value(d.after, -1);        // (the line the new one follows, in the new text)
            if (placed < 0) continue;
            patchAt(scene, line, var, [&](QJsonObject& o) {
                o["locked"] = statementInfo(placed + 2, var, "lock", QString(), d.indent);
            });
        }
    });
}

bool ScenePanel::placementHasNumbers(const QJsonObject& target)
{
    return target["placement"].toObject()["has_numbers"].toBool();
}

bool ScenePanel::pointLacksInfluence(const QJsonObject& target) const
{
    if (!pointTakesInfluence(target) && !foundPointTakesInfluence(target)) return false;
    const QJsonArray call = target["placement"].toObject()["call"].toArray();
    if (call.size() != 4) return false;                                     // (no call to write it in)
    static const QString kNumber = QStringLiteral(R"([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)");
    static const QRegularExpression keyword(QStringLiteral(R"(\binfluence\s*=)")), isVar(QStringLiteral(R"(\binfluence\s*=\s*var\()")),
                                    typed(QStringLiteral(R"(\binfluence\s*=\s*%1(?=\s*[,)#]|\s*$))").arg(kNumber));
    bool said = false;
    for (int l = call[0].toInt() - 1; l <= call[2].toInt() - 1; ++l)
    {
        const QString line = lineText(l);
        if (isVar.match(line).hasMatch()) return false;
        if (!keyword.match(line).hasMatch()) continue;
        said = true;
        if (typed.match(line).hasMatch()) return true;                      // (a number that is typed: it becomes a var() with its value)
    }
    return !said;                                                           // (an influence that is an expression is the script's own)
}

void ScenePanel::appendCallArguments(const QJsonArray& call, const QStringList& args, QList<TextEdit>& edits) const
{
    if (call.size() != 4 || args.isEmpty()) return;
    const int first = call[0].toInt() - 1, L = call[2].toInt() - 1, col = call[3].toInt() - 1;     // (col: before the ")")
    // The last character before the ")" that is not white space, which may be on a line above: "(" -- the call has no arguments yet --, "," or the end of the last argument
    QChar last;
    int ll = L, cc = col;
    while (ll >= 0)
    {
        const QString line = lineText(ll).left(cc);
        int k = int(line.size()) - 1;
        while (k >= 0 && line[k].isSpace()) --k;
        if (k >= 0) { last = line[k]; cc = k + 1; break; }
        if (--ll >= 0) cc = int(lineText(ll).size());
    }
    const QString indent = indentOf(lineText(first));
    const QString inner = indent + "    ";
    const QString closing = lineText(L).left(col);
    if (L > first && closing.trimmed().isEmpty())
    {
        // A call laid out over lines, one argument to a line, the ")" on a line of its own: the arguments are lines of their own before it -- after the comma of the one before
        // them, or with that comma put in when the call was written without one
        if (last == ',' || last == '(')
        {
            QString added;
            for (const QString& a : args) added += "    " + a + ",\n" + closing;
            edits << TextEdit{L, col, L, col, added};
        }
        else
        {
            QString added = ",";
            for (int i = 0; i < args.size(); ++i) added += "\n" + closing + "    " + args[i] + (i + 1 < args.size() ? "," : "");
            edits << TextEdit{ll, cc, ll, cc, added};
        }
        return;
    }
    // A call on one line, or one with its ")" after an argument: the arguments are lines of their own after the last one, and the ")" goes down under the statement
    QString added = (last == ',' || last == '(') ? QString() : QString(",");
    for (const QString& a : args) added += "\n" + inner + a + ",";
    added += "\n" + indent;
    edits << TextEdit{L, col, L, col, added};
}

void ScenePanel::removeCallArgument(const QJsonArray& span, QList<TextEdit>& edits) const
{
    if (span.size() != 4) return;
    const int l0 = span[0].toInt() - 1, c0 = span[1].toInt(), l1 = span[2].toInt() - 1, c1 = span[3].toInt();
    const QString firstLine = lineText(l0), lastLine = lineText(l1);
    // What follows the argument on its last line: the comma that ends it, and the rest
    int k = c1;
    while (k < lastLine.size() && lastLine[k].isSpace()) ++k;
    const bool comma = k < lastLine.size() && lastLine[k] == ',';
    if (comma) ++k;
    const QString rest = lastLine.mid(k);
    if (firstLine.left(c0).trimmed().isEmpty() && (rest.trimmed().isEmpty() || rest.trimmed().startsWith('#')) && comma)
    {
        edits << deleteLines(l0, l1);               // (the argument has its lines to itself: they go)
        return;
    }
    if (comma)
    {
        while (k < lastLine.size() && lastLine[k].isSpace()) ++k;       // (it goes with its comma and the space after it)
        edits << TextEdit{l0, c0, l1, k, QString()};
        return;
    }
    // The last argument, with no comma after it: the comma before it goes with it
    int b = c0;
    while (b > 0 && firstLine[b - 1].isSpace()) --b;
    if (b > 0 && firstLine[b - 1] == ',') --b; else b = c0;
    edits << TextEdit{l0, b, l1, c1, QString()};
}

bool ScenePanel::placementEdits(const QJsonObject& target, const QList<QPair<QString, QString>>& set, const QStringList& remove, QList<TextEdit>& edits, ModeImports& imports,
                                const QString& before)
{
    const QString var = target["var"].toString();
    const QJsonObject pl = target["placement"].toObject();
    const QString form = pl["form"].toString("none");
    const bool statement = form == "statement";
    const QJsonObject written = pl["args"].toObject();
    // (the lines this edit is written at are checked to be what the rows say: the caller writes nothing when m_lineMismatch says one is not)
    if (!lineIs(target["line"].toInt() - 1, var, "definition")) return false;
    if (statement && !lineIs(pl["line"].toInt() - 1, var, "place")) return false;
    QStringList fresh;                                      // (the arguments that are not in the text yet)
    static const QString kNumber = QStringLiteral(R"([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)");
    auto influenceWritten = [&]() {
        const QJsonArray call = pl["call"].toArray();
        if (call.size() != 4) return false;
        const QRegularExpression keyword(QStringLiteral(R"(\binfluence\s*=\s*)")), value(QStringLiteral(R"(\binfluence\s*=\s*(%1)(?=\s*[,)#]|\s*$))").arg(kNumber));
        for (int l = call[0].toInt() - 1; l <= call[2].toInt() - 1; ++l)
        {
            const QString line = lineText(l);
            if (!keyword.match(line).hasMatch()) continue;
            const auto m = value.match(line);
            if (m.hasMatch()) edits << TextEdit{l, int(m.capturedStart(1)), l, int(m.capturedEnd(1)), "var(" + m.captured(1) + ")"};
            return true;
        }
        return false;
    };
    for (const auto& s : set)
    {
        if (s.first == QLatin1String("alpha") && !written.contains(s.first))
        {
            bool own = false;
            for (const auto& row : target["args"].toArray())
                if (row.toObject()["param"].toString() == QLatin1String("alpha") && !row.toObject()["default"].toBool()) own = true;
            if (own) continue;
        }
        if (written.contains(s.first))
        {
            const auto span = written[s.first].toObject()["span"].toArray();
            if (span.size() == 4)
            {
                QString text = s.second;
                const int l0 = span[0].toInt() - 1, c0 = span[1].toInt(), l1 = span[2].toInt() - 1, c1 = span[3].toInt();
                if (l0 == l1 && c1 > c0)
                {
                    const QString old = lineText(l0).mid(c0, c1 - c0).trimmed();
                    if (old.contains(QStringLiteral("var("))) continue;
                    const QRegularExpression triple(QStringLiteral(R"(^\(\s*(%1)\s*,\s*(%1)\s*,\s*(%1)\s*\)$)").arg(kNumber)), one(QStringLiteral("^(%1)$").arg(kNumber)),
                        pair(QStringLiteral(R"(^\(\s*(%1)\s*,\s*(%1)\s*\)$)").arg(kNumber));
                    const auto t = triple.match(old);
                    const auto o = one.match(old);
                    const auto two = pair.match(old);
                    if (t.hasMatch()) text = "(var(" + t.captured(1) + "), var(" + t.captured(2) + "), var(" + t.captured(3) + "))";
                    else if (two.hasMatch() && s.first == "position") text = "(var(" + two.captured(1) + "), var(" + two.captured(2) + "), var(0))";
                    else if (o.hasMatch() && s.first == "scale") text = "(var(" + o.captured(1) + "), var(" + o.captured(1) + "), var(" + o.captured(1) + "))";
                }
                edits << TextEdit{l0, c0, l1, c1, text};
            }
        }
        else if (s.first == "influence" && influenceWritten())
        {
            // (written already: not asked for again)
        }
        else fresh << s.first + "=" + s.second;
    }
    if (statement)
    {
        // (a `place` statement that is left with no argument goes)
        int left = int(written.size());
        for (const QString& name : remove) if (written.contains(name)) --left;
        if (left <= 0 && fresh.isEmpty() && set.isEmpty())
        {
            edits << deleteLines(pl["line"].toInt() - 1, pl["end_line"].toInt() - 1);
            return true;
        }
    }
    for (const QString& name : remove)
    {
        if (written.contains(name)) removeCallArgument(written[name].toObject()["arg_span"].toArray(), edits);
    }
    if (fresh.isEmpty()) return true;
    if (statement || pl["placeable"].toBool() || foundPointTakesInfluence(target))
    {
        appendCallArguments(pl["call"].toArray(), fresh, edits);
        return true;
    }
    // A model that is not made by a call that takes the arguments (a part of an import, a sum, a name for another): a statement under its definition -- and under the numbers exposed
    // for its surfaces
    const QString indent = indentOf(lineText(target["line"].toInt() - 1));
    const QString in = indent + "    ";
    const int after = target.contains("handles") ? target["handles"].toObject()["end_line"].toInt() - 1 : target["end_line"].toInt() - 1;
    QString block = before + "\n" + indent + var + " = place(\n" + in + var + ",\n";
    for (const QString& a : fresh) block += in + a + ",\n";
    block += indent + ")";
    const QString lastText = lineText(after);
    edits << TextEdit{after, int(lastText.size()), after, int(lastText.size()), block};
    imports.gizmo = true;
    return true;
}

void ScenePanel::writePlacement(const QJsonObject& target, const QString& argument)
{
    if (deferItems({target}, T("writing the placement"), [this, argument](const QList<QJsonObject>& f) { writePlacement(f[0], argument); })) return;
    if (!target.contains("var") || target["failed"].toBool() || target["reassigned"].toBool()) return;
    const QString var = target["var"].toString();
    if (target["carried"].toBool() && argument != "alpha" && target["placement"].toObject()["args"].toObject().isEmpty())
    {
        notify(T("%1 stands where the models it is made of put it: moving, turning or scaling it moves them. Drag its gizmo, or change the position of one of its parts.").arg(var));
        return;
    }
    QList<QPair<QString, QString>> wanted;
    if (argument == "alpha") wanted << qMakePair(QString("alpha"), placementDefault("alpha"));
    else wanted = gizmoArguments(!copyHasNoScale(target) && !symmetryModel(target), pointTakesInfluence(target), !pointTakesInfluence(target) || pointIsUsed(m_scene["items"].toArray(), target), positionDefault(atDrawnMiddle(target)));
    // (what is written stays as it is: only what is missing is added)
    const QJsonObject written = target["placement"].toObject()["args"].toObject();
    QList<QPair<QString, QString>> fresh;
    for (const auto& w : wanted) if (!written.contains(w.first)) fresh << w;
    m_selectArg = qMakePair(var, argument);
    m_selectArgTries = 0;
    if (fresh.isEmpty()) return;
    QList<TextEdit> edits;
    ModeImports imports;
    m_lineMismatch.clear();
    if (!placementEdits(target, fresh, QStringList(), edits, imports)) { m_selectArg = QPair<QString, QString>(); refuseOutOfDate(); return; }
    if (imports.gizmo) addImportIfMissing(edits, "place", "placement");
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, "Place " + var));
}

void ScenePanel::alignPathExtrudeProfiles()
{
    if (!m_support || !m_source || m_textUnreadable || !m_scene["run_done"].toBool() || m_scene["errored"].toBool()) return;
    // (a drag of the hand writes the numbers it moves: the profile is not touched under it, and is put on the path when the button is let go)
    if (QApplication::mouseButtons() != Qt::NoButton)
    {
        QTimer::singleShot(150, this, [this] { alignPathExtrudeProfiles(); });
        return;
    }
    const QString source = m_source();
    const QString md5 = md5Hex(source);
    if (m_scene["source_md5"].toString() != md5 || md5 == m_alignedMd5) return;
    m_alignedMd5 = md5;
    if (!source.contains("path_extrude")) return;
    QJsonObject request;
    request["op"] = "path_extrude_profile_align";
    request["source"] = source;
    QString error;
    const QString answer = m_support("profile_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    if (answer.isEmpty()) return;
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    QList<TextEdit> edits;
    for (const auto v : doc["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (edits.isEmpty()) return;
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, doc["label"].toString()));
}

void ScenePanel::patchGizmoModes()
{
    // When the gizmo is shown is the state of the tree's gizmo button, which the program keeps by the name of the model (the script does not say): the scene of a run is given it
    if (m_gizmoModes.isEmpty()) return;
    QJsonArray items = m_scene["items"].toArray();
    for (int i = 0; i < items.size(); ++i)
    {
        QJsonObject o = items[i].toObject();
        if (o["kind"].toString() == "import" || !o.contains("var")) continue;
        const auto m = m_gizmoModes.constFind(o["var"].toString());
        if (m == m_gizmoModes.constEnd()) continue;
        o["mode"] = *m;
        o["mode_explicit"] = true;
        items[i] = o;
    }
    m_scene["items"] = items;
}

void ScenePanel::announceGizmoModes()
{
    m_modeByLine.clear();
    for (auto it = m_gizmoModes.constBegin(); it != m_gizmoModes.constEnd(); ++it)
    {
        const QJsonObject item = itemForVar(it.key());
        if (item.isEmpty()) continue;
        const int m = it.value() == "never" ? 1 : it.value() == "always" ? 2 : 0;
        for (int line : linesOf(item)) m_modeByLine[line] = m;
    }
    emit(gizmoModesChanged());
}

int ScenePanel::gizmoModeOfLine(int line0) const
{
    const int own = m_modeByLine.value(line0, -1);
    if (own == 1) return own;                       // (a gizmo that its button hides stays hidden)
    if (!m_openFieldKeys.isEmpty())
        for (const Model& m : fieldPointModels())
            if (linesOf(m.item).contains(line0)) return 2;           // (the lines that display the point: the shape of it is known by the one that shows it)
    return own;
}

// The points the open fields are made of -- a field that is made of a `point(...)`: the point of `radial_field`, of `distance_to_point` --, as models
QList<ScenePanel::Model> ScenePanel::fieldPointModels() const
{
    QList<Model> out;
    if (m_openFieldKeys.isEmpty()) return out;
    for (const auto v : m_scene["items"].toArray())
    {
        const QJsonObject f = v.toObject();
        if (f["type"].toString() != "field" || f["failed"].toBool()) continue;
        const QString key = f.contains("var") ? f["var"].toString() : "line:" + QString::number(f["line"].toInt());
        if (!m_openFieldKeys.contains(key)) continue;
        for (const QString& input : directInputs(f))
        {
            const QJsonObject p = itemForVar(input);
            if (p.isEmpty() || (!pointTakesInfluence(p) && !foundPointTakesInfluence(p)) || p["failed"].toBool() || !p["visible"].toBool(true)) continue;
            bool listed = false;
            for (const Model& m : out) listed = listed || keyOf(m.item) == keyOf(p);
            if (!listed) out << Model{p, QString(), 0};
        }
    }
    return out;
}

void ScenePanel::setOpenFieldKeys(const QStringList& keys)
{
    if (keys == m_openFieldKeys) return;
    m_openFieldKeys = keys;
    // (the points of the fields that are open are made ready to be dragged -- their numbers, and their influence, are written -- and show their gizmos; the ones of a field that closed hide theirs)
    m_prepareTimer.start();
    emit(gizmoModesChanged());
}

QString ScenePanel::handlesBlock(const QJsonObject& target, QString* why, bool* later) const
{
    // The lines that make a shape's surfaces draggable (`x = handles(x, [var(...), ...])`), indented like its definition
    QString error;
    const QString text = m_handlesSource ? m_handlesSource(target["var"].toString(), &error) : QString();
    if (text.isEmpty())
    {
        // (`later`: the script has not been run since the model was made -- the numbers are there once it has, and are asked for again then -- and not that the model has none)
        if (later) *later = error.isEmpty() || error.contains("is not a shape of the last run");
        const QString reason = error.isEmpty() ? T("the script has not been run") : error;
        if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
            fprintf(stderr, "[handles] %s: %s\n", target["var"].toString().toUtf8().constData(), reason.toUtf8().constData());
        if (why) *why = T("Cannot make %1 draggable: %2").arg(target["var"].toString(), reason);
        return QString();
    }
    const QString indent = indentOf(lineText(target["line"].toInt() - 1));
    QStringList lines = text.split('\n');
    for (auto& l : lines) l = indent + l;
    return lines.join('\n');
}

void ScenePanel::addHandles(const QJsonObject& target)
{
    if (deferItems({target}, T("making its surfaces draggable"), [this](const QList<QJsonObject>& f) { addHandles(f[0]); })) return;
    // (the shape's menu: the numbers of a shape too big to get them by being selected)
    if (target.isEmpty() || !target.contains("var")) return;
    QString why;
    const QString block = handlesBlock(target, &why);
    if (block.isEmpty())
    {
        notify(why);
        return;
    }
    const int b = target["end_line"].toInt() - 1;
    const QString last = lineText(b);
    QList<TextEdit> edits;
    edits << TextEdit{b, int(last.size()), b, int(last.size()), "\n" + block};
    addImportIfMissing(edits, "handles", "handles");
    emit(editScript(edits, "Make " + target["var"].toString() + " draggable by its surfaces"));
}

void ScenePanel::setCacheButton(QTreeWidgetItem* row, const QJsonObject& target)
{
    const bool on = !target.contains("cache_off");          // (on unless the script says render_cache(x, False))
    // What the cache did is looked up by the line that displays the shape
    const int line0 = (target.contains("display_line") ? target["display_line"].toInt() : target["line"].toInt()) - 1;
    QString state = on ? "on" : "off", words;
    if (on && m_cacheStates.contains(line0))
    {
        const QString s = m_cacheStates[line0];         // "state|words"
        state = s.section('|', 0, 0);
        words = s.section('|', 1);
    }
    row->setIcon(COL_CACHE, cacheIcon(state));
    QString tip = on ? T("Render cache: on (the default)") : T("Render cache: off");
    if (!words.isEmpty()) tip += "  ·  " + words;
    tip += on ? T("\nClick: turn it off for this shape (writes render_cache(x, False) under its definition)")
              : T("\nClick: turn it back on (deletes its render_cache line)");
    row->setToolTip(COL_CACHE, tip);
}

void ScenePanel::setCacheStates(const QHash<int, QString>& states)
{
    if (states == m_cacheStates) return;
    m_cacheStates = states;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        if (row->icon(COL_CACHE).isNull()) continue;
        const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
        const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const auto target = type == "part" ? gizmoTarget(it, row->data(COL_NAME, ROLE_PART).toInt()) : it;
        if (!target.isEmpty()) setCacheButton(row, target);
    }
    fitButtonColumns(m_tree);
}

void ScenePanel::toggleCache(const QJsonObject& target)
{
    // (the button: the other way of what it is now)
    if (!target.isEmpty()) applyCache({target}, target.contains("cache_off"));
}

void ScenePanel::applyCache(const QList<QJsonObject>& targets, bool on)
{
    if (deferItems(targets, T("the render cache"), [this, on](const QList<QJsonObject>& f) { applyCache(f, on); })) return;
    if (targets.size() == 1 && targets[0]["kind"].toString() == "display")
    {
        // (a displayed expression is on by default: it is named first, as the handles button does, and the line that
        // turns the cache off goes in once the script has run again)
        if (!on) nameThen(targets[0], "cache");
        return;
    }
    QList<TextEdit> edits;
    QStringList names;
    bool needImport = false;
    // What the tree does with each (the cache lines are `x = render_cache(x, False)`; `placed` is the line a new one follows)
    struct Done { QJsonObject t; int placed; QString indent; };
    QList<Done> done;
    for (const auto& t : targets)
    {
        if (t["kind"].toString() == "display" || !t.contains("var")) continue;
        const QString var = t["var"].toString();
        int placed = -1;
        QString indent;
        if (on)
        {
            // Off by a line `x = render_cache(x, False)`: the line goes, and it is on again (the default)
            if (!t.contains("cache_off")) continue;
            const auto c = t["cache_off"].toObject();
            if (!lineIs(c["line"].toInt() - 1, var, "render_cache")) { refuseOutOfDate(); return; }
            edits << deleteLines(c["line"].toInt() - 1, c["end_line"].toInt() - 1);
        }
        else
        {
            if (t.contains("cache_off")) continue;                    // (off already)
            if (t.contains("cache"))
            {
                // On, and said so by a line `x = render_cache(x)`: the line becomes the one that says off
                const auto c = t["cache"].toObject();
                const int a = c["line"].toInt() - 1, b = c["end_line"].toInt() - 1;
                if (!lineIs(a, var, "render_cache")) { refuseOutOfDate(); return; }
                indent = indentOf(lineText(a));
                edits << TextEdit{a, 0, b, int(lineText(b).size()), indent + var + " = render_cache(" + var + ", False)"};
            }
            else
            {
                // On by default: the line that turns it off goes under the definition, and under the numbers exposed
                // for its surfaces, its handles and its lock: the cache is the last of what is done to the shape, so
                // that it keeps the shape as it is shown
                if (!lineIs(t["line"].toInt() - 1, var, "definition")) { refuseOutOfDate(); return; }
                int after = t["end_line"].toInt() - 1;
                for (const char* key : {"handles", "gizmo", "locked", "custom_resolution"})
                {
                    if (t.contains(key)) after = std::max(after, t[key].toObject()["end_line"].toInt() - 1);
                }
                indent = indentOf(lineText(t["line"].toInt() - 1));
                const QString last = lineText(after);
                edits << TextEdit{after, int(last.size()), after, int(last.size()),
                                  "\n" + indent + var + " = render_cache(" + var + ", False)"};
                needImport = true;
                placed = after;
            }
        }
        done << Done{t, placed, indent};
        names << var;
    }
    if (edits.isEmpty()) return;
    if (needImport) addImportIfMissing(edits, "render_cache", "render_cache");
    // The tree follows the edit at once
    editFollowed(edits, QString(on ? "Render cache on: " : "Render cache off: ") + names.join(", "),
                 [done, on](QJsonObject& scene, const QVector<int>& moved) {
        for (const auto& d : done)
        {
            const int line = moved.value(d.t["line"].toInt() - 1, -1) + 1;
            if (line <= 0) continue;
            const QString var = d.t["var"].toString();
            patchAt(scene, line, var, [&](QJsonObject& o) {
                if (on)
                {
                    o.remove("cache_off");
                }
                else if (d.t.contains("cache"))
                {
                    // (the line that said it was on says it is off now: the same lines)
                    const QJsonObject c = o["cache"].toObject();
                    o.remove("cache");
                    o["cache_off"] = statementInfo(c["line"].toInt(), var, "render_cache", ", False", d.indent);
                }
                else if (d.placed >= 0)
                {
                    const int at = moved.value(d.placed, -1);
                    if (at >= 0) o["cache_off"] = statementInfo(at + 2, var, "render_cache", ", False", d.indent);
                }
            });
        }
    });
}

TextEdit ScenePanel::deleteLines(int a, int b) const
{
    const QStringList lines = m_source ? m_source().split('\n') : QStringList();
    if (a < 0 || b >= lines.size() || a > b) return TextEdit{0, 0, 0, 0, QString()};
    if (b + 1 < lines.size()) return TextEdit{a, 0, b + 1, 0, QString()};
    if (a > 0) return TextEdit{a - 1, int(lines[a - 1].size()), b, int(lines[b].size()), QString()};
    return TextEdit{a, 0, b, int(lines[b].size()), QString()};
}

void ScenePanel::deleteRow(QTreeWidgetItem* row)
{
    if (row->data(COL_NAME, ROLE_TYPE).toString() == "section")
    {
        // The heading goes, the models stay (they belong to the section above it then): only the line of the comment is deleted
        const auto so = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const int line = so["line"].toInt() - 1;
        static const QRegularExpression heading(R"(^\s*#\s*(SECTION\b|%%))");
        if (!heading.match(lineText(line)).hasMatch())
        {
            refuseOutOfDate();
            return;
        }
        editFollowed(QList<TextEdit>{deleteLines(line, line)}, "Delete section " + so["name"].toString(), [](QJsonObject&, const QVector<int>&) {});
        return;
    }
    {
        // (a row is found again by its key when the script has run: the rows are made anew)
        const QString key = row->data(COL_NAME, ROLE_KEY).toString();
        if (deferEdit([this, key] {
                for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
                {
                    if ((*i)->data(COL_NAME, ROLE_KEY).toString() == key) { deleteRow(*i); return; }
                }
            }, "deleting"))
            return;
    }
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    if (type == "setting")
    {
        // (the render settings are lines of the code, changed there and never deleted from here: only a model's own resolution is a row
        // that goes)
        if (!row->data(COL_NAME, ROLE_KEY).toString().startsWith("setting:custom_resolution:")) return;
        if (it.contains("line"))
        {
            const QList<TextEdit> edit{deleteLines(it["line"].toInt() - 1, it["end_line"].toInt() - 1)};
            const QString what = "Delete " + it["text"].toString();
            // (the resolution of a model of its own is a block of its model: its row goes with its line, at once.  What a render setting
            // goes back to is the run's to say)
            const QString key = row->data(COL_NAME, ROLE_KEY).toString();
            if (key.startsWith("setting:custom_resolution:"))
            {
                if (!lineIs(it["line"].toInt() - 1, key.mid(int(QString("setting:custom_resolution:").size())), "custom_resolution"))
                {
                    refuseOutOfDate();
                    return;
                }
                editFollowed(edit, what, [](QJsonObject&, const QVector<int>&) {});
            }
            else
            {
                emit(editScript(edit, what));
            }
        }
        return;
    }
    if (type == "bcgroup") return;              // (a group is not a model: the conditions in it are deleted one by one)
    if (type == "dep")
    {
        deleteReferences({qMakePair(it, row->data(COL_NAME, ROLE_PART).toString())});
        return;
    }
    if (type == "part")
    {
        const auto parts = it["parts"].toArray();
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        if (k >= 0 && k < parts.size() && parts[k].toObject().contains("var"))
        {
            deleteItem(itemForVar(parts[k].toObject()["var"].toString()));
        }
        return;
    }
    deleteItem(it);
}

void ScenePanel::deleteItem(const QJsonObject& it)
{
    deleteItems({it});
}

QJsonObject ScenePanel::selectedModelFacts() const
{
    for (const Model& m : selectedModels())
    {
        const QJsonObject it = m.item;
        if (!it.contains("var") || !it.contains("line") || !it.contains("end_line")) continue;
        return QJsonObject{{"name", it["var"].toString()}, {"type", it["type"].toString()}, {"line", it["line"].toInt()}, {"end_line", it["end_line"].toInt()}};
    }
    return QJsonObject();
}

void ScenePanel::extrudeSelected()
{
    // The Extruding > extrude entry of the menus on the selected models.  A 2D shape and a path (a curve) selected together are a path_extrude: the shape swept along the path.
    // What neither takes (a body, a material ...) is refused as the menu greys it: with a word of why
    {
        bool shape2d = false, path = false;
        for (const Model& m : operandsFor(-1))
        {
            const QString type = m.item["type"].toString();
            shape2d = shape2d || type == "profile";
            path = path || type == "curve";
        }
        if (shape2d && path && entryAllowed("operation", "path_extrude", -1))
        {
            double reach = 10.0;
            const QList<Model> operands = operandsFor(-1);
            if (!operands.isEmpty())
            {
                const QJsonArray box = operands[0].item["bounds"].toArray();
                if (box.size() == 2)
                {
                    const QJsonArray lo = box[0].toArray(), hi = box[1].toArray();
                    double extent = 0.0;
                    for (int k = 0; k < 3 && k < lo.size() && k < hi.size(); ++k) extent = std::max(extent, hi[k].toDouble() - lo[k].toDouble());
                    if (extent > 1e-6) reach = extent;
                }
            }
            createFromMenu("operation", "path_extrude", QVector3D(0, 0, 0), reach, -1, m_generation);
            return;
        }
    }
    if (!entryAllowed("operation", "extrude", -1))
    {
        notify(T("Extrude pulls a 2D shape into a solid: select a 2D shape first (a circle, a rectangle, a triangle, a polygon, a profile ...); with a path selected as well, the shape is swept along it."));
        return;
    }
    // (how far it is pulled: createFromMenu makes it of the size of the shape, 10 where it has none)
    createFromMenu("operation", "extrude", QVector3D(0, 0, 0), 10.0, -1, m_generation);
}

int ScenePanel::selectedModelLine() const
{
    for (const Model& m : selectedModels())
    {
        if (m.item.contains("var") && m.item.contains("display_line")) return m.item["display_line"].toInt() - 1;
    }
    return -1;
}

QString ScenePanel::bodyOfFeature(const QJsonObject& item, int depth) const
{
    // The body a face, an edge or a point is on: the model it is made of, followed through the features that are made of features (`face_center(select_surface(cone, ...))`)
    if (depth > 8) return QString();
    for (const auto dv : item["deps"].toArray())
    {
        const QJsonObject dep = itemForVar(dv.toString());
        if (dep.isEmpty()) continue;
        const QString type = dep["type"].toString();
        if (type == "surface" || type == "point" || type == "curve")
        {
            const QString deeper = bodyOfFeature(dep, depth + 1);
            if (!deeper.isEmpty()) return deeper;
            continue;
        }
        if (type == "solid" || type == "lattice" || type == "import" || type == "block" || type.isEmpty()) return dep["var"].toString();
    }
    return QString();
}

void ScenePanel::snapSelected()
{
    // S: the faces, edges and points that are selected -- made on two bodies -- say, in the order they were selected, how the body of the first is moved onto the other (see
    // fieldes.stdlib.snapping).  A snap makes nothing: the move is written into the placement of that body, `position=` and `rotation=`, where the gizmo writes it, so the mesh that
    // is drawn is carried to its new place; the places the faces and points on the body were made at go with it, in the same edit
    if (deferEdit([this] { snapSelected(); }, T("snapping"))) return;
    QList<Model> features;
    for (const Model& m : selectedModels())
    {
        const QString type = m.item["type"].toString();
        if (m.item.contains("var") && (type == "surface" || type == "point" || type == "curve")) features << m;
    }
    if (features.size() < 2)
    {
        notify(T("Select the faces, edges and points on the two bodies first -- at least one on each -- and press S: the body of the first one is snapped onto the other."));
        return;
    }
    QStringList bodies;
    for (const Model& m : features)
    {
        const QString body = bodyOfFeature(m.item);
        if (!body.isEmpty() && !bodies.contains(body)) bodies << body;
    }
    if (bodies.isEmpty())
    {
        notify(T("None of the selected features is on a body (a point of the scene is no body): make the faces and points on the bodies, with the right-click menu of each."));
        return;
    }
    if (bodies.size() > 2)
    {
        notify(T("The selected features are on %1 bodies: a snap puts one body onto another, so they are on two.").arg(bodies.size()));
        return;
    }
    if (bodies.size() < 2)
    {
        bool others = false;
        for (const Model& m : features) others = others || bodyOfFeature(m.item).isEmpty();
        if (!others)
        {
            notify(T("All the selected features are on %1: select some on the body it goes onto, or a point of the scene.").arg(bodies[0]));
            return;
        }
    }
    const QJsonObject moving = itemForVar(bodies[0]);
    if (moving.isEmpty() || !moving.contains("var") || moving["failed"].toBool() || moving["reassigned"].toBool() || moving.contains("locked") || symmetryImageModel(moving) || !m_support)
    {
        notify(T("%1 cannot be moved: it is locked, it did not run, or it is the image of a symmetry (move the model it is made from).").arg(bodies[0]));
        return;
    }
    // Where the body has to be placed is worked out by the program of the script (it knows the faces and points as they are), as the text of the two arguments
    QJsonArray names, written;
    for (const Model& m : features) names << m.item["var"].toString();
    const QJsonObject placementArgs = moving["placement"].toObject()["args"].toObject();
    for (const QString& key : placementArgs.keys()) written << key;
    QJsonObject request;
    request["features"] = names;
    request["body"] = bodies[0];
    request["written"] = written;
    request["source"] = m_source ? m_source() : QString();
    QString error;
    const QString answer = m_support("snap_placement", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    if (doc.isEmpty() || doc.contains("error"))
    {
        notify(doc.contains("error") ? doc["error"].toString() : error.isEmpty() ? T("The snap could not be worked out.") : error);
        return;
    }
    // The gizmo's arguments of the body: the position and the rotation that snap it, and a scale (as the gizmo writes them) when the call has none
    QList<QPair<QString, QString>> set;
    set << qMakePair(QString("position"), doc["position"].toString()) << qMakePair(QString("rotation"), doc["rotation"].toString());
    if (doc["scale"].toBool() && !copyHasNoScale(moving) && !symmetryModel(moving) && !placementArgs.contains("scale")) set << qMakePair(QString("scale"), placementDefault("scale"));
    QList<TextEdit> edits;
    ModeImports imports;
    m_lineMismatch.clear();
    if (!placementEdits(moving, set, QStringList(), edits, imports)) { refuseOutOfDate(); return; }
    // (the places the faces, edges and points of the body were made at, moved with it: in the coordinates of the script as it is now, like the edit above)
    for (const auto v : doc["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (!m_lineMismatch.isEmpty()) { refuseOutOfDate(); return; }
    if (imports.gizmo) addImportIfMissing(edits, "place", "placement");
    m_selectNew = bodies[0];                 // (the body that moved is selected when the script has run: its gizmo is there to drag)
    m_selectNewTries = 0;
    emit(editScript(edits, "Snap " + bodies[0]));
    QStringList stay;
    for (const auto v : doc["left"].toArray()) stay << v.toString();
    if (!stay.isEmpty()) notify(T("%1 stay where they were: their place is not written as numbers, so they did not go with the body.").arg(stay.join(", ")));
}

void ScenePanel::setOriginFromSelection()
{
    if (deferEdit([this] { setOriginFromSelection(); }, T("setting the origin of a model"))) return;
    QJsonObject body, point;
    int bodies = 0, points = 0;
    for (const Model& m : selectedModels())
    {
        if (m.item["type"].toString() == "point") { point = m.item; ++points; }
        else { body = m.item; ++bodies; }
    }
    if (bodies != 1 || points != 1)
    {
        notify(T("Origin: select one model and one point. The point becomes the origin of the model -- the point it turns and scales about, where its gizmo is -- and the model stays where it is."));
        return;
    }
    const QString name = body["var"].toString(body["label"].toString());
    if (!body.contains("var") || !point.contains("var") || body["failed"].toBool() || body["reassigned"].toBool() || body.contains("locked") || linkedModel(body) || symmetryModel(body) || symmetryImageModel(body) || !m_support)
    {
        notify(T("%1 cannot be changed: it is locked, it did not run, or it is a copy or the image of a symmetry.").arg(name));
        return;
    }
    QJsonObject request;
    request["body"] = body["var"].toString();
    request["point"] = point["var"].toString();
    QString error;
    const QString answer = m_support("origin_placement", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    if (doc.isEmpty() || doc.contains("error"))
    {
        notify(doc.contains("error") ? doc["error"].toString() : error.isEmpty() ? T("The origin could not be worked out.") : error);
        return;
    }
    QList<QPair<QString, QString>> set;
    set << qMakePair(QString("origin"), doc["origin"].toString());
    if (doc["position_changed"].toBool()) set << qMakePair(QString("position"), doc["position"].toString());
    QList<TextEdit> edits;
    ModeImports imports;
    m_lineMismatch.clear();
    if (!placementEdits(body, set, QStringList(), edits, imports) || !m_lineMismatch.isEmpty()) { refuseOutOfDate(); return; }
    if (imports.gizmo) addImportIfMissing(edits, "place", "placement");
    m_selectNew = body["var"].toString();                  // (the model is selected again when the script has run: its gizmo is at the new origin)
    m_selectNewTries = 0;
    emit(editScript(edits, "Origin of " + body["var"].toString()));
}

void ScenePanel::deleteSelected()
{
    QList<QJsonObject> items;
    for (const Model& m : selectedModels()) items << m.item;
    // (a shadow that is selected is a reference: it is taken out of its call)
    QList<QPair<QJsonObject, QString>> refs;
    for (auto row : m_tree->selectedItems())
    {
        if (row->data(COL_NAME, ROLE_TYPE).toString() == "dep")
            refs << qMakePair(row->data(COL_NAME, ROLE_ITEM).toJsonObject(), row->data(COL_NAME, ROLE_PART).toString());
    }
    if (items.isEmpty() && refs.isEmpty()) { notify(T("Select a model first.")); return; }
    if (!refs.isEmpty())
    {
        QStringList keys;
        for (const auto& it : items) keys << keyOf(it);
        deleteReferences(refs);
        // (the models selected with them are deleted from the script as it is now)
        QList<QJsonObject> again;
        for (const QString& k : keys)
        {
            const QJsonObject o = itemByKey(k);
            if (!o.isEmpty()) again << o;
        }
        if (!again.isEmpty()) deleteItems(again);
        return;
    }
    deleteItems(items);
}

namespace {

// `text` with the name `from` made `to` wherever it is a name: not a keyword argument (`f(from=1)`), an attribute (`.from`), part of
// another name, or inside a string
QString renamedIn(const QString& text, const QString& from, const QString& to)
{
    const QRegularExpression re("(?<![\\w.])" + QRegularExpression::escape(from) + "(?!\\w)");
    QString out;
    int last = 0;
    for (auto m = re.globalMatch(text); m.hasNext(); )
    {
        const auto hit = m.next();
        const int a = hit.capturedStart(), b = hit.capturedEnd();
        // (a keyword argument: after "(" or ",", before a single "=")
        int before = a - 1;
        while (before >= 0 && text[before] == ' ') --before;
        int after = b;
        while (after < text.size() && text[after] == ' ') ++after;
        const bool keyword = before >= 0 && (text[before] == '(' || text[before] == ',') && after < text.size() &&
                             text[after] == '=' && !(after + 1 < text.size() && text[after + 1] == '=');
        // (inside a string: an odd number of quotes of one kind before it on its line)
        const int lineStart = text.lastIndexOf('\n', a) + 1;
        const QString head = text.mid(lineStart, a - lineStart);
        const bool inString = head.count('"') % 2 == 1 || head.count('\'') % 2 == 1;
        if (keyword || inString) continue;
        out += text.mid(last, a - last) + to;
        last = b;
    }
    return out + text.mid(last);
}

}   // namespace

// The lines of a model's statements as they are in the script: its definition (with its placement arguments), the line that shows or hides it,
// handles(), render_cache() and lock() lines
QString ScenePanel::groupText(const QJsonObject& it) const
{
    QStringList out;
    for (const auto& r : groupRanges(it, false))
        for (int l = r.first; l <= r.second; ++l) out << lineText(l);
    return out.join('\n');
}

// A free name for a copy of `name`: its number counted up (`box_1`: `box_2`), or a number added to it
QString ScenePanel::copyName(const QString& name, const QSet<QString>& taken, bool part) const
{
    static const QRegularExpression numbered(R"(^(.*)_(\d+)$)");
    const auto m = numbered.match(name);
    const QString base = (m.hasMatch() && !part) ? m.captured(1) : name;
    int n = (m.hasMatch() && !part) ? m.captured(2).toInt() + 1 : 2;
    const QString src = m_source ? m_source() : QString();
    for (;; ++n)
    {
        const QString candidate = base + "_" + QString::number(n);
        if (taken.contains(candidate)) continue;
        if (QRegularExpression("\\b" + QRegularExpression::escape(candidate) + "\\b").match(src).hasMatch()) continue;
        return candidate;
    }
}

// The models that Ctrl+D / Ctrl+C work on: the selected ones that are defined by a statement of their own (an import is
// imported again by importing the file, not by copying its statement)
QList<QJsonObject> ScenePanel::copyableModels() const
{
    QList<QJsonObject> out;
    for (const Model& m : selectedModels())
    {
        if (!m.item.contains("var") || m.item["kind"].toString() == "import" || m.item["failed"].toBool()) continue;
        out << m.item;
    }
    return out;
}

// The statements of a plain copy of these models, with free names (`taken` is the names in use; `chosen` gets the names of the copies of the models asked for, `extra` those of the
// points that were copied along).  A profile or a line is copied with the points it is made of: the copy has points of its own, so it is moved without moving the original
QList<TextEdit> ScenePanel::plainCopyEdits(const QList<QJsonObject>& selected, QSet<QString>& taken, QStringList& chosen, QStringList& extra) const
{
    QList<QJsonObject> items;
    auto listed = [&](const QJsonObject& m) {
        for (const auto& e : items)
        {
            if (keyOf(e) == keyOf(m)) return true;
        }
        return false;
    };
    QSet<QString> asked;
    for (const auto& it : selected) asked << keyOf(it);
    for (const auto& it : selected)
    {
        const QString callee = it["callee"].toString();
        if (callee == "profile" || callee == "polyline" || callee == "spline" || callee == "morph_polyhedron" || callee == "morph_body")
        {
            for (const QString& input : directInputs(it))
            {
                const QJsonObject p = itemForVar(input);
                if (p.isEmpty() || !p.contains("var") || (p["type"].toString() != "point" && p["callee"].toString() != "point") || listed(p)) continue;
                items << p;
            }
        }
        if (!listed(it)) items << it;
    }
    const QString src = m_source ? m_source() : QString();
    const QStringList lines = src.split('\n');
    QList<QPair<QString, QString>> renames;                       // old name, new name
    for (const auto& it : items)
    {
        const QString old = it["var"].toString();
        const QString fresh = copyName(old, taken, it.contains("part_of"));
        taken << fresh;
        renames << qMakePair(old, fresh);
    }
    QList<TextEdit> edits;
    for (int i = 0; i < items.size(); ++i)
    {
        QString text = groupText(items[i]);
        for (const auto& r : renames) text = renamedIn(text, r.first, r.second);
        const int at = groupEnd(items[i]);
        if (at < lines.size()) edits << TextEdit{at, 0, at, 0, text + "\n"};
        else edits << TextEdit{int(lines.size()) - 1, int(lines.last().size()), int(lines.size()) - 1, int(lines.last().size()),
                               "\n" + text};
        (asked.contains(keyOf(items[i])) ? chosen : extra) << renames[i].second;
    }
    return edits;
}

// The models that Shift+D and Ctrl+D act on: the selected ones, an import (its parts are what is copied) in place of its row; and a displayed expression that has no name -- it is
// given one first, and the copy is made once the script has run (`m_pending`, mode "copy" or "link")
QList<QJsonObject> ScenePanel::modelsToDuplicate(const char* mode)
{
    QList<QJsonObject> out;
    // The models of the selected rows, in the order they were selected.  (The rows are read here, not through selectedModels(): the row of an import that is a list of parts is
    // not a model that one describes by an expression, and it is a row that is duplicated by its parts)
    QList<QJsonObject> models;
    {
        QHash<QString, QTreeWidgetItem*> rows;
        for (auto row : m_tree->selectedItems()) rows[row->data(COL_NAME, ROLE_KEY).toString()] = row;
        QStringList order = m_selectOrder;
        for (auto it = rows.constBegin(); it != rows.constEnd(); ++it)
        {
            if (!order.contains(it.key())) order << it.key();
        }
        QSet<QString> listed;
        for (const QString& key : order)
        {
            auto row = rows.value(key);
            if (!row) continue;
            QJsonObject item = modelOfRow(row);
            if (item.isEmpty() && row->data(COL_NAME, ROLE_TYPE).toString() == "item")
            {
                // (the row of an import that is a list of parts -- `parts = import_model(path)` -- names no variable of its own: it is the import, which stands for its parts)
                const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
                if (it["kind"].toString() == "import" && !it["failed"].toBool()) item = it;
            }
            if (item.isEmpty() || listed.contains(keyOf(item))) continue;
            listed << keyOf(item);
            models << item;
        }
    }
    QList<QJsonObject> displays;                // (expressions displayed on their own: they have no name yet)
    for (const QJsonObject& m : models)
    {
        if (m["kind"].toString() == "display") displays << m;
    }
    QSet<QString> seen;
    for (const QJsonObject& m : models)
    {
        if (m["kind"].toString() == "import")
        {
            // (an import is its parts: they are the models that are copied or linked -- a copy of the import statement would import the file again under the same names)
            const int before = int(out.size());
            const QJsonArray all = m_scene["items"].toArray();
            for (const auto v : all)
            {
                const QJsonObject p = v.toObject();
                if (!p.contains("var") || !p.contains("part_of") || p["failed"].toBool() || seen.contains(keyOf(p))) continue;
                if (p["part_of"].toInt(-1) != m["line"].toInt()) continue;           // (a part says the line of its import)
                seen << keyOf(p);
                out << p;
            }
            // (an import that is one part -- `part, (lo, hi) = import_model(path)[0]` -- has no parts under it: it is the model itself)
            if (int(out.size()) == before && m.contains("var") && !m["failed"].toBool() && !seen.contains(keyOf(m)))
            {
                seen << keyOf(m);
                out << m;
            }
            continue;
        }
        if (!m.contains("var") || m["failed"].toBool() || seen.contains(keyOf(m))) continue;
        seen << keyOf(m);
        out << m;
    }
    if (!displays.isEmpty())
    {
        // (the expressions are named, all in one edit, and the models that already have a name are copied or linked with them once the script has run)
        QStringList together;
        for (const QJsonObject& m : out) together << m["var"].toString();
        nameAllThen(displays, together, mode);
        return QList<QJsonObject>();
    }
    return out;
}

bool ScenePanel::nameAllThen(const QList<QJsonObject>& displays, const QStringList& together, const QString& mode)
{
    // `sphere(3)` and `box(...)` selected together: "sphere_1 = sphere(3)" and a line "sphere_1" under it for each, in one edit (as the gizmo button does for several), and the
    // mode ("copy", "link") is applied to all of them -- and to `together`, the models that had a name -- once the script has run again
    if (!m_pending.var.isEmpty()) return false;
    QList<TextEdit> edits;
    QStringList names;
    for (const QJsonObject& target : displays)
    {
        const QString name = target["new_var"].toString();
        const auto span = target["span"].toArray();            // [line, column, end line, end column]
        if (name.isEmpty() || span.size() != 4 || names.contains(name)) continue;
        const int a = span[0].toInt() - 1, b = span[2].toInt() - 1;
        // The text may have changed since the scene was made: the expression must still start there
        const QString head = target["label"].toString().section("...", 0, 0).left(12).simplified();
        if (lineText(a).mid(span[1].toInt()).simplified().left(head.size()) != head) continue;
        const QString last = lineText(b);
        edits << TextEdit{a, span[1].toInt(), a, span[1].toInt(), name + " = "};
        edits << TextEdit{b, int(last.size()), b, int(last.size()), "\n" + name};
        names << name;
    }
    if (names.isEmpty()) return false;
    m_pending = Pending{names[0], mode, 0, names.mid(1) + together};
    emit(editScript(edits, "Name " + names.join(", ")));
    return true;
}

void ScenePanel::duplicateSelected()
{
    duplicateModels(modelsToDuplicate("copy"));
}

void ScenePanel::duplicateModels(const QList<QJsonObject>& items)
{
    if (items.isEmpty())
    {
        if (m_pending.var.isEmpty()) notify(T("Select a model to duplicate first."));
        return;
    }
    if (m_editPending && m_editClock.elapsed() < 20000)
    {
        m_afterRun = [=] { duplicateModels(items); };          // (the script is being edited to get the models ready: the scene is a run behind)
        return;
    }
    QSet<QString> taken;
    QStringList chosen, extra;
    const QList<TextEdit> edits = plainCopyEdits(items, taken, chosen, extra);
    m_selectNew = chosen.last();
    m_selectNewMore = chosen.mid(0, chosen.size() - 1);
    m_selectNewTries = 0;
    emit(editScript(edits, "Duplicate " + (chosen + extra).join(", ")));
}

void ScenePanel::duplicateLinkedSelected()
{
    linkModels(modelsToDuplicate("link"));
}

void ScenePanel::linkModels(const QList<QJsonObject>& selected)
{
    if (selected.isEmpty())
    {
        if (m_pending.var.isEmpty()) notify(T("Select a model to link first."));
        return;
    }
    if (m_editPending && m_editClock.elapsed() < 20000)
    {
        m_afterRun = [=] { linkModels(selected); };            // (the script is being edited to get the models ready: the scene is a run behind)
        return;
    }
    // Every model is cloned the same way: `copy = instance(model)` under it, with a gizmo of its own that starts where the original is (it is moved and turned, not scaled).  What a
    // clone IS -- the original's value, placed by that gizmo -- is the library's, for every kind of model: a shape is placed by its field, a profile or a line through the images of its
    // points, and a model that has no shape or place (a material, an analysis, the conditions of one) is its own value, which `instance` hands back.  Nothing here knows kinds
    QSet<QString> listedKeys;
    QList<QJsonObject> clones;
    for (const auto& it : selected)
    {
        if (listedKeys.contains(keyOf(it))) continue;
        listedKeys << keyOf(it);
        clones << it;
    }
    const QString src = m_source ? m_source() : QString();
    const QStringList lines = src.split('\n');
    QSet<QString> taken;
    QStringList fresh;
    for (const auto& it : clones)
    {
        fresh << copyName(it["var"].toString(), taken, it.contains("part_of"));
        taken << fresh.last();
    }
    QList<TextEdit> edits;
    QStringList made;
    for (int k = 0; k < clones.size(); ++k)
    {
        const QJsonObject& it = clones[k];
        const QString old = it["var"].toString(), name = fresh[k];
        const QString indent = indentOf(lineText(it["line"].toInt() - 1));
        // (the original is only referred to -- `# shadow:` -- always: taken into the copy it would move away from where it is and look like what the copy is made of)
        // The copy is where the original is and turned as it is, to start with -- its position and rotation are written with the numbers the original's has -- but the numbers are its own: a
        // copy follows the SHAPE of its original, not where it is or how it is turned
        const QString originalText = groupText(it);
        auto tupleOf = [&](const QString& key) -> QString {
            const int at = originalText.indexOf(key + "=(");
            if (at < 0) return QString();
            const int from = at + int(key.size()) + 1;
            int depth = 0;
            for (int j = from; j < originalText.size(); ++j)
            {
                if (originalText[j] == '(') ++depth;
                else if (originalText[j] == ')' && --depth == 0) return originalText.mid(from, j - from + 1);
            }
            return QString();
        };
        QString move = tupleOf("position"), rotate = tupleOf("rotation"), scaleText = tupleOf("scale");
        const bool pointsBody = it["callee"].toString() == "morph_body" || it["callee"].toString() == "morph_polyhedron";
        if (pointsBody && (move.isEmpty() || rotate.isEmpty()))
        {
            const QJsonArray box = it["bounds"].toArray();
            if (box.size() == 2 && box[0].toArray().size() == 3 && box[1].toArray().size() == 3)
            {
                auto n = [&](int i) { return "var(" + QString::number(0.5 * (box[0].toArray()[i].toDouble() + box[1].toArray()[i].toDouble()), 'g', 8) + ")"; };
                move = "(" + n(0) + ", " + n(1) + ", " + n(2) + ")";
                rotate = "(var(0), var(0), var(0))";
            }
        }
        // (an original that has no placement yet -- it was never selected -- is given the clone's from zero: a clone with none would be the very same shape, and is not drawn apart from it.
        // A profile or a line has a gizmo without numbers -- its points have them -- but its clone has numbers of its own)
        if ((move.isEmpty() || rotate.isEmpty()) && (!it["no_gizmo"].toBool() || it["outline"].toBool()))
        {
            move = "(var(0), var(0), var(0))";
            rotate = move;
        }
        // (a copy has a scale of its own like a position and a rotation -- the numbers of the original's, so that it starts as the original is -- except the copy of a profile or a line: placed through the images of its points)
        const bool outlineClone = it["type"].toString() == "profile" || it["type"].toString() == "curve";
        if (!outlineClone && scaleText.isEmpty() && !move.isEmpty()) scaleText = "(var(1), var(1), var(1))";
        QString call = indent + name + " = instance(" + old + ")";
        if (!move.isEmpty() && !rotate.isEmpty())
        {
            const QString in = indent + "    ";
            call = indent + name + " = instance(\n" + in + old + ",\n" + in + "position=" + move + ",\n" + in + "rotation=" + rotate + ",\n"
                   + (outlineClone || scaleText.isEmpty() ? QString() : in + "scale=" + scaleText + ",\n") + indent + ")";
        }
        // (the original is only referred to -- `# shadow:` -- always: taken into the copy it would move away from where it is and look like what the copy is made of)
        const QString statement = markShadow(call, old);
        const QString text = statement + "\n" + indent + name;
        const int at = groupEnd(it);
        if (at < lines.size()) edits << TextEdit{at, 0, at, 0, text + "\n"};
        else edits << TextEdit{int(lines.size()) - 1, int(lines.last().size()), int(lines.size()) - 1, int(lines.last().size()), "\n" + text};
        made << name;
    }
    static const QRegularExpression starImport(R"(^\s*from\s+fieldes\s+import\s+\*)", QRegularExpression::MultilineOption);
    if (!starImport.match(src).hasMatch()) edits << TextEdit{0, 0, 0, 0, "from fieldes import *\n\n"};
    m_selectNew = made.last();
    m_selectNewMore = made.mid(0, made.size() - 1);
    m_selectNewTries = 0;
    emit(editScript(edits, "Link " + made.join(", ")));
}

void ScenePanel::copySelected()
{
    const QList<QJsonObject> items = copyableModels();
    if (items.isEmpty()) { notify(T("Select a model to copy first.")); return; }
    if (m_editPending && m_editClock.elapsed() < 20000)
    {
        m_afterRun = [=] { copySelected(); };                  // (the lines selecting a model writes are not in its statements yet)
        return;
    }
    m_copied.clear();
    m_copiedPart.clear();
    QStringList all;
    for (const auto& it : items)
    {
        if (it.contains("part_of")) m_copiedPart << it["var"].toString();         // (a part of an import: its number is not a copy count)
        m_copied << qMakePair(it["var"].toString(), groupText(it));
        all << m_copied.last().second;
    }
    m_copiedText = all.join("\n");
    QApplication::clipboard()->setText(m_copiedText);
    notify((items.size() == 1 ? T("Copied %1 model: Ctrl+V pastes it.") : T("Copied %1 models: Ctrl+V pastes them.")).arg(items.size()));
}

void ScenePanel::pasteModels()
{
    // (what the tree copied, unless the clipboard has been given something else since: that is what the user means to paste)
    auto plain = [](QString t) { return t.remove('\r').trimmed(); };
    const QString now = plain(QApplication::clipboard()->text());
    if (m_copied.isEmpty())
    {
        notify(T("Nothing copied from the model tree: select models and press Ctrl+C first."));
        return;
    }
    if (!now.isEmpty() && now != plain(m_copiedText))
    {
        notify(T("The clipboard holds something else than the models copied from the tree: copy them again (Ctrl+C) to paste them."));
        return;
    }
    const QString src = m_source ? m_source() : QString();
    const QStringList lines = src.split('\n');
    // (the copies go under the last selected model; with none selected, at the end of the script)
    QJsonObject after;
    const QList<Model> picked = selectedModels();
    if (!picked.isEmpty()) after = picked.last().item;
    if (m_editPending && m_editClock.elapsed() < 20000)
    {
        m_afterRun = [=] { pasteModels(); };
        return;
    }
    QSet<QString> taken;
    QList<QPair<QString, QString>> renames;
    for (const auto& c : m_copied)
    {
        // (a name the script does not have yet -- a copy pasted into another script -- is kept)
        const bool exists = QRegularExpression("\\b" + QRegularExpression::escape(c.first) + "\\b").match(src).hasMatch();
        const QString name = exists || taken.contains(c.first) ? copyName(c.first, taken, m_copiedPart.contains(c.first)) : c.first;
        taken << name;
        renames << qMakePair(c.first, name);
    }
    QStringList blocks;
    for (const auto& c : m_copied)
    {
        QString text = c.second;
        for (const auto& r : renames) text = renamedIn(text, r.first, r.second);
        blocks << text;
    }
    const QString text = blocks.join("\n");
    static const QRegularExpression starImport(R"(^\s*from\s+fieldes\s+import\s+\*)", QRegularExpression::MultilineOption);
    const QString star = starImport.match(src).hasMatch() ? QString() : QString("from fieldes import *\n\n");
    QList<TextEdit> edits;
    int cursorAfter = -1;               // (pasted at the insertion point: the text cursor goes under what was pasted)
    if (!after.isEmpty() && after.contains("end_line"))
    {
        const int at = groupEnd(after);
        if (at < lines.size()) edits << TextEdit{at, 0, at, 0, text + "\n"};
        else edits << TextEdit{int(lines.size()) - 1, int(lines.last().size()), int(lines.size()) - 1, int(lines.last().size()),
                               "\n" + text};
        if (!star.isEmpty()) edits << TextEdit{0, 0, 0, 0, star};
    }
    else if (const int point = insertionLine(lines); point >= 0)
    {
        // (nothing selected, and the insertion point is somewhere in the script: the copies go there, above the row it is above)
        edits << TextEdit{point, 0, point, 0, (point == 0 ? star : QString()) + text + "\n\n"};
        if (point > 0 && !star.isEmpty()) edits << TextEdit{0, 0, 0, 0, star};
        shiftInsertKey(int((text + "\n\n").count('\n')) + (star.isEmpty() ? 0 : int(star.count('\n'))));
        cursorAfter = point + int((text + "\n\n").count('\n')) + (star.isEmpty() ? 0 : int(star.count('\n')));
    }
    else
    {
        int last = int(lines.size()) - 1;
        while (last >= 0 && lines[last].trimmed().isEmpty()) --last;
        if (last < 0)
        {
            // (an empty script: the import of the library, then the models)
            edits << TextEdit{0, 0, int(lines.size()) - 1, int(lines.last().size()), star + text + "\n"};
        }
        else
        {
            edits << TextEdit{last, int(lines[last].size()), last, int(lines[last].size()), "\n\n" + text};
            if (!star.isEmpty()) edits << TextEdit{0, 0, 0, 0, star};
        }
    }
    m_selectNew = renames.last().second;
    m_selectNewTries = 0;
    emit(editScript(edits, "Paste " + renames.last().second));
    if (cursorAfter >= 0) emit(insertionChosen(cursorAfter, false));
}

void ScenePanel::deleteReferences(const QList<QPair<QJsonObject, QString>>& refs)
{
    for (const auto& r : refs)
    {
        if (!r.first["stale"].toBool()) continue;
        m_afterRun = [=] { deleteReferences(refs); };           // (its inputs are only known once the script has run)
        return;
    }
    Rewire w;
    QStringList names, from;
    for (const auto& r : refs)
    {
        const QJsonObject model = itemBefore(r.second, r.first["line"].toInt());
        if (model.isEmpty()) continue;
        wireRemove(w, r.first, model);
        if (!names.contains(r.second)) names << r.second;
        if (!from.contains(r.first["var"].toString())) from << r.first["var"].toString();
    }
    if (w.edits.isEmpty()) return;
    const QString what = T("Take %1 out of %2").arg(names.join(", "), from.join(", "));
    const QStringList before = (m_source ? m_source() : QString()).split('\n');
    QStringList lines = before;
    QVector<int> origin(lines.size());
    for (int i = 0; i < origin.size(); ++i) origin[i] = i;
    QStringList targets;
    QHash<QString, int> newLength;
    QString why;
    if (!wireStage(w, lines, &targets, &newLength, &why))
    {
        notify(why);
        return;
    }
    wireDropGone(lines, origin);
    applyLines(before, lines, what, origin, QList<ColShift>(), targets, newLength);
}

void ScenePanel::deleteByLine(int line0)
{
    QList<QJsonObject> items;
    for (const Model& m : operandsFor(line0)) items << m.item;
    if (items.isEmpty()) return;
    deleteItems(items);
}

void ScenePanel::deleteItems(const QList<QJsonObject>& items, bool automatic)
{
    if (deferItems(items, "deleting", [this, automatic](const QList<QJsonObject>& f) { deleteItems(f, automatic); })) return;
    // What goes: the statement(s) of each item, the line showing it, the line hiding it, its
    // handles() lines -- and, for a list of an import's parts, the same for every part variable made from it
    QList<QJsonObject> all;
    QStringList whats;
    QSet<QString> seen;
    for (const auto& it : items)
    {
        if (it.isEmpty() || seen.contains(keyOf(it))) continue;
        seen << keyOf(it);
        all << it;
        whats << (it.contains("var") ? it["var"].toString() : it["label"].toString());
        if (it["kind"].toString() == "import" && it.contains("list_var"))
        {
            for (const auto v : m_scene["items"].toArray())
            {
                const auto o = v.toObject();
                if (o.contains("part_of") && o["part_of"].toInt() == it["line"].toInt()) all << o;
            }
        }
    }
    // A profile (or a line) is made of its points: when it goes, the points that only it was made of go with it -- they were made for it, and would stay behind as dots with nothing
    // to do.  A point that anything else still uses stays
    {
        QSet<QString> gone;
        for (const auto& o : all) gone << keyOf(o);
        QList<QJsonObject> points;
        for (bool again = true; again; )
        {
        again = false;
        for (const auto& o : all)
        {
            const QString callee = o["callee"].toString();
            if (callee != "profile" && callee != "polyline" && callee != "spline" && callee != "morph_polyhedron" && callee != "morph_body") continue;
            for (const QString& name : directInputs(o))
            {
                const QJsonObject p = itemForVar(name);
                // (a point whose statement failed to run has no type, but it is still `point(...)`)
                if (p.isEmpty() || (p["type"].toString() != "point" && p["callee"].toString() != "point") || gone.contains(keyOf(p))) continue;
                // (used = named anywhere in another statement that stays: as an argument, a keyword or deeper in an expression)
                bool used = false;
                for (const auto v : m_scene["items"].toArray())
                {
                    const auto c = v.toObject();
                    if (gone.contains(keyOf(c)) || keyOf(c) == keyOf(p)) continue;
                    for (const auto iv : c["inputs"].toArray()) used = used || iv.toObject()["name"].toString() == name;
                }
                if (used) continue;
                points << p;
                gone << keyOf(p);
                again = true;
            }
        }
        }
        for (const auto& p : points) all << p;
    }
    // The images of a model (`image = symmetry_image(model, ...)`) are made for it and have no numbers of their own: they go with it -- an image that stayed would name a model
    // that is not there.  (The images of the points of a profile go with those points, when the points go)
    {
        QSet<QString> gone;
        for (const auto& o : all) gone << keyOf(o);
        for (int i = 0; i < all.size(); ++i)
        {
            if (all[i]["callee"].toString() == "symmetry_image" || all[i]["symmetry_image"].toBool())
            {
                for (const QString& name : directInputs(all[i]))
                {
                    const QJsonObject original = itemForVar(name);
                    if (original.isEmpty() || original["callee"].toString() != "point" || gone.contains(keyOf(original))) continue;
                    all << original;
                    gone << keyOf(original);
                }
            }
            const QString var = all[i]["var"].toString();
            if (var.isEmpty()) continue;
            for (const auto v : m_scene["items"].toArray())
            {
                const auto c = v.toObject();
                if (gone.contains(keyOf(c)) || !symmetryImageModel(c) || !directInputs(c).contains(var)) continue;
                all << c;
                gone << keyOf(c);
            }
        }
    }
    if (all.isEmpty()) return;
    // Every line that goes is checked to be the line the rows say it is (see lineIs): rows of another text than the script's would
    // have a definition, a lock or a gizmo line of ANOTHER model deleted.  Nothing is written when one is not
    m_lineMismatch.clear();
    for (const auto& o : all)
    {
        if (o.contains("var") || o.contains("list_var"))
        {
            const QString var = o.contains("var") ? o["var"].toString() : o["list_var"].toString();
            lineIs(o["line"].toInt() - 1, var, "definition");
            if (o.contains("display_line")) lineIs(o["display_line"].toInt() - 1, var, "display");
            if (o.contains("hidden_line")) lineIs(o["hidden_line"].toInt() - 1, var, "hidden");
            static const QList<QPair<const char*, const char*>> blocks = {
                {"gizmo", "place"}, {"handles", "handles"}, {"cache", "render_cache"}, {"cache_off", "render_cache"},
                {"locked", "lock"}, {"custom_resolution", "custom_resolution"}};
            for (const auto& b : blocks)
            {
                if (o.contains(b.first)) lineIs(o[b.first].toObject()["line"].toInt() - 1, var, QString::fromLatin1(b.second));
            }
        }
        else if (o["kind"].toString() == "display")
        {
            lineIsExpression(o["line"].toInt() - 1, o);
        }
        if (!m_lineMismatch.isEmpty())
        {
            refuseOutOfDate();
            return;
        }
    }
    QList<int> sharedLines;
    QList<QPair<int, int>> ranges;                  // 0-based, inclusive
    QStringList names;
    for (const auto& o : all)
    {
        ranges << qMakePair(o["line"].toInt() - 1, o["end_line"].toInt() - 1);
        if ((o["callee"].toString() == "morph_polyhedron" || o["callee"].toString() == "morph_body") && o.contains("var"))
        {
            const QStringList text = m_source ? m_source().split('\n') : QStringList();
            static const QRegularExpression beginMark(R"(^\s*#\s*fieldes-internal:\s*begin\b)"), endMark(R"(^\s*#\s*fieldes-internal:\s*end\b)");
            int last = o["line"].toInt() - 2;                         // (the line above the call, but for blank ones)
            while (last >= 0 && last < text.size() && text[last].trimmed().isEmpty()) --last;
            if (last >= 0 && last < text.size() && endMark.match(text[last]).hasMatch())
            {
                int first = last;
                while (first >= 0 && !beginMark.match(text[first]).hasMatch()) --first;
                bool ours = false;
                for (int k = qMax(0, first); first >= 0 && k <= last; ++k) ours = ours || text[k].contains(o["var"].toString() + "_faces");
                if (first >= 0 && ours) ranges << qMakePair(first, last);
            }
        }
        if (o.contains("display_line"))
        {
            const int L = o["display_line"].toInt() - 1;
            if (namesShown(lineText(L)).isEmpty()) ranges << qMakePair(L, L);
            else sharedLines << L;
        }
        if (o.contains("hidden_line")) ranges << qMakePair(o["hidden_line"].toInt() - 1, o["hidden_line"].toInt() - 1);
        for (const char* key : {"gizmo", "handles", "cache", "cache_off", "locked", "custom_resolution"})
        {
            if (!o.contains(key)) continue;
            const auto h = o[key].toObject();
            ranges << qMakePair(h["line"].toInt() - 1, h["end_line"].toInt() - 1);
        }
        for (const char* key : {"var", "list_var", "part_tuple_var"})
        {
            if (o.contains(key) && !names.contains(o[key].toString())) names << o[key].toString();
        }
    }
    QHash<int, QString> shared;
    for (int L : sharedLines)
    {
        const QString t = lineText(L);
        QStringList left = namesShown(t);
        for (const auto& n : names) left.removeAll(n);
        if (left.isEmpty()) ranges << qMakePair(L, L);
        else shared[L] = indentOf(t) + left.join(", ");
    }
    std::sort(ranges.begin(), ranges.end());
    QList<QPair<int, int>> merged;
    for (const auto& r : ranges)
    {
        if (r.first < 0 || r.second < r.first) continue;
        if (!merged.isEmpty() && r.first <= merged.last().second + 1)
            merged.last().second = std::max(merged.last().second, r.second);
        else
            merged << r;
    }
    if (merged.isEmpty()) return;

    // The models that are made of what is deleted keep their statements: the input that is gone is a placeholder where it was written
    // (`move(..., v=(5, 0, 0))`), or is taken out of the list it was in -- nothing is left that names a model that is not there
    Rewire rewire;
    QList<QPair<int, int>> rewritten;                // (the statements that are rewritten: the lines that use the names are not "users" any more)
    {
        QSet<QString> goneKeys;
        for (const auto& o : all) goneKeys << keyOf(o);
        for (const auto v : m_scene["items"].toArray())
        {
            const auto c = v.toObject();
            if (goneKeys.contains(keyOf(c)) || c["failed"].toBool()) continue;
            // (every place the call is given the model: its arguments, the ones it is given by keyword -- `boundaries=[a, b]`, `material=m` -- and
            // what it is used in inside an expression)
            QStringList given;
            for (const auto iv : c["inputs"].toArray()) given << iv.toObject()["name"].toString();
            bool uses = false;
            for (const auto& o : all)
            {
                if (!o.contains("var") || !given.contains(o["var"].toString())) continue;
                wireRemove(rewire, c, o);
                uses = true;
            }
            if (uses) rewritten << qMakePair(c["line"].toInt() - 1, c["end_line"].toInt() - 1);
        }
    }

    for (auto line = shared.constBegin(); line != shared.constEnd(); ++line) rewritten << qMakePair(line.key(), line.key());

    // Does the rest of the script still use what is deleted?
    const QStringList lines = m_source ? m_source().split('\n') : QStringList();
    QStringList users;
    for (int L = 0; L < lines.size(); ++L)
    {
        bool gone = false;
        for (const auto& r : merged) gone |= (L >= r.first && L <= r.second);
        for (const auto& r : rewritten) gone |= (L >= r.first && L <= r.second);
        if (gone) continue;
        QString text = lines[L];
        const int hash = text.indexOf('#');
        if (hash >= 0) text = text.left(hash);
        for (const QString& n : names)
        {
            if (QRegularExpression("\b" + QRegularExpression::escape(n) + "\b").match(text).hasMatch())
            {
                users << QString::number(L + 1);
                break;
            }
        }
    }
    const QString what = whats.size() <= 3 ? whats.join(", ") : T("%1 models").arg(whats.size());
    if (automatic && !users.isEmpty()) return;               // (a lost edge that something else of the script still uses stays: nothing is written that would fail)
    if (!users.isEmpty() && !qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
    {
        QMessageBox box(QMessageBox::Question, T("Delete"), T("Delete %1?").arg(what), QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setInformativeText((users.size() > 1 ? T("The script still uses %1 on lines %2: those lines will fail until you edit them.")
                                                 : T("The script still uses %1 on line %2: those lines will fail until you edit them."))
                                   .arg(names.join(", "), users.mid(0, 8).join(", ") + (users.size() > 8 ? ", ..." : "")));
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes) return;
    }

    if (!rewire.edits.isEmpty() || !shared.isEmpty())
    {
        // One edit: the models that were made of what goes are rewritten, and the lines of what goes are dropped
        const QStringList before = m_source ? m_source().split('\n') : QStringList();
        QStringList staged = before;
        QVector<int> origin(staged.size());
        for (int i = 0; i < origin.size(); ++i) origin[i] = i;
        QStringList targets;
        QHash<QString, int> newLength;
        QString why;
        for (auto line = shared.constBegin(); line != shared.constEnd(); ++line)
            if (line.key() >= 0 && line.key() < staged.size()) staged[line.key()] = line.value();
        if (!wireStage(rewire, staged, &targets, &newLength, &why))
        {
            notify(why);
            return;
        }
        for (const auto& r : merged)
            for (int L = r.first; L <= r.second && L < staged.size(); ++L) staged[L] = kGone;
        wireDropGone(staged, origin);
        m_autoDeleted = automatic;
        applyLines(before, staged, "Delete " + what, origin, QList<ColShift>(), targets, newLength);
        return;
    }
    QList<TextEdit> edits;
    for (const auto& r : merged) edits << deleteLines(r.first, r.second);
    // The rows go at once: the lines of the statements are gone, every line under them has moved up, and what an operation that is
    // deleted was made of is on its own again (the prediction works that out from the lines).  The run follows
    m_autoDeleted = automatic;
    editFollowed(edits, "Delete " + what, [](QJsonObject&, const QVector<int>&) {});
}

void ScenePanel::scheduleLostEdges()
{
    scheduleBodyPositions();
    bool any = false;
    if (m_scene["run_done"].toBool() && !m_scene["errored"].toBool())
        for (const auto v : m_scene["items"].toArray()) any = any || v.toObject()["lost"].toBool();
    const int generation = ++m_lostGeneration;         // (every scene starts the wait again; one that holds no lost edge ends it)
    if (!any) return;
    QTimer::singleShot(900, this, [this, generation] { if (generation == m_lostGeneration) removeLostEdges(); });
}

void ScenePanel::removeLostEdges()
{
    if (QGuiApplication::mouseButtons() != Qt::NoButton)
    {
        const int generation = ++m_lostGeneration;     // (a gesture is on: ask again when it is over)
        QTimer::singleShot(500, this, [this, generation] { if (generation == m_lostGeneration) removeLostEdges(); });
        return;
    }
    QList<QJsonObject> lost;
    QStringList names;
    if (m_scene["run_done"].toBool() && !m_scene["errored"].toBool())
    {
        for (const auto v : m_scene["items"].toArray())
        {
            const auto it = v.toObject();
            if (!it["lost"].toBool() || it["failed"].toBool() || !it.contains("var")) continue;
            lost << it;
            names << it["var"].toString();
        }
    }
    if (lost.isEmpty()) return;
    m_autoDeleted = false;
    deleteItems(lost, true);
    if (!m_autoDeleted) return;                        // (something else in the script still uses it: it stays, nothing is written)
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION") || !isVisible()) return;
    QSettings settings(QSettings::defaultFormat(), QSettings::UserScope, "FielDes", "FielDes");
    if (!settings.value("notify/lostEdges", true).toBool()) return;
    QMessageBox box(QMessageBox::Information, T("Edge removed"),
                    names.size() == 1 ? T("The edge %1 can no longer follow its object after this change, so it was removed from the script.").arg(names[0])
                                      : T("%1 edges can no longer follow their object after this change, so they were removed from the script: %2.").arg(names.size()).arg(names.join(", ")),
                    QMessageBox::Ok, this);
    box.setInformativeText(T("What was made of it has a placeholder (...) where it was, so the script still runs. Undo (Ctrl+Z) brings it back."));
    auto* again = new QCheckBox(T("Don't show this again"), &box);
    box.setCheckBox(again);
    box.exec();
    if (again->isChecked()) settings.setValue("notify/lostEdges", false);       // (Settings > Edge removal notice turns it on again)
}

void ScenePanel::removeGizmo(const QJsonObject& target)
{
    if (deferItems({target}, T("removing its placement"), [this](const QList<QJsonObject>& f) { removeGizmo(f[0]); })) return;
    QList<TextEdit> edits;
    ModeImports imports;
    m_lineMismatch.clear();
    if (!placementEdits(target, QList<QPair<QString, QString>>(), QStringList{"position", "rotation", "scale", "alpha"}, edits, imports)) { refuseOutOfDate(); return; }
    if (edits.isEmpty()) return;
    emit(editScript(edits, "Remove the placement of " + target["var"].toString()));
}

void ScenePanel::reimportPart(const QJsonObject& imp, int part)
{
    if (deferItems({imp}, T("importing the part again"), [this, part](const QList<QJsonObject>& f) { reimportPart(f[0], part); })) return;
    // What was done to the part in the script is undone (its placement arguments and handles() lines are deleted)...
    QList<TextEdit> edits;
    const QJsonObject target = gizmoTarget(imp, part);
    for (const char* key : {"gizmo", "handles"})
    {
        if (!target.contains(key)) continue;
        const auto h = target[key].toObject();
        if (!lineIs(h["line"].toInt() - 1, target["var"].toString(), QString::fromLatin1(key[0] == 'g' ? "place" : "handles")))
        {
            refuseOutOfDate();
            return;
        }
        edits << deleteLines(h["line"].toInt() - 1, h["end_line"].toInt() - 1);
    }
    // ...and the file is read again: the import call's rev= goes up (see reimport)
    reimportEdit(imp, edits);
    if (edits.isEmpty()) return;
    emit(editScript(edits, QString("Reimport part %1 of %2").arg(part).arg(imp["label"].toString())));
}

void ScenePanel::resetImport(const QJsonObject& imp, bool ask)
{
    if (deferItems({imp}, T("resetting the import"), [this, ask](const QList<QJsonObject>& f) { resetImport(f[0], ask); })) return;
    const QString path = imp["path"].toString();
    if (path.isEmpty()) return;
    const QString label = imp["label"].toString();
    const QString cacheFile = path + ".fieldes-cache.py";
    const QString treesDir = path + ".fieldes-cache.trees";

    // The edits of the import's parts by dragging: their placement arguments and handles() lines
    QList<QJsonObject> handled;
    auto consider = [&](const QJsonObject& o) {
        if (!o.isEmpty() && (o.contains("gizmo") || o.contains("handles"))) handled << o;
    };
    if (imp.contains("var")) consider(imp);
    for (const auto pv : imp["parts"].toArray())
    {
        const auto p = pv.toObject();
        if (p.contains("var")) consider(itemForVar(p["var"].toString()));
    }

    if (ask)
    {
        QString what = T("Delete the cache of %1 and import it afresh?").arg(label);
        QString more = QFileInfo::exists(cacheFile) || QDir(treesDir).exists()
            ? T("The import cache is deleted and rebuilt on the next run (this can take a while).")
            : T("There is no cache; the file is imported afresh.");
        if (!handled.isEmpty())
        {
            more += T("\n\nThe handle edits of %1 part(s) are removed from the script.").arg(handled.size());
        }
        QMessageBox box(QMessageBox::Question, T("Reset import"), what, QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setInformativeText(more);
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes) return;
    }

    // Delete the placement arguments and the handles() line of each
    QList<TextEdit> edits;
    for (const auto& t : handled)
    {
        for (const char* key : {"gizmo", "handles"})
        {
            if (!t.contains(key)) continue;
            const auto h = t[key].toObject();
            if (!lineIs(h["line"].toInt() - 1, t["var"].toString(), QString::fromLatin1(key[0] == 'g' ? "place" : "handles")))
            {
                refuseOutOfDate();
                return;                         // (before the cache is deleted: nothing has been done)
            }
            edits << deleteLines(h["line"].toInt() - 1, h["end_line"].toInt() - 1);
        }
    }

    // ...and the cache: the import is rebuilt (and its cache written again) by the run
    QFile::remove(cacheFile);
    QDir(treesDir).removeRecursively();
    QDir(path + ".fieldes-tessellation").removeRecursively();          // (the tessellated import's tessellation)
    if (!edits.isEmpty())
    {
        emit(editScript(edits, "Reset " + label));
    }
    else
    {
        emit(rerunRequested());
    }
}

// The menu of the row of an import: how the file is imported (the function the statement calls), and the row's own buttons
void ScenePanel::importMenu(const QJsonObject& it, const QPoint& global)
{
    auto menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setToolTipsVisible(true);
    const QString current = it["func"].toString();
    struct Way { const char* func; QString title; QString tip; };
    static const Way ways[] = {
        {"import_model", T("Import (automatic)"),
         T("Each part is reconstructed as exact CSG, or tessellated if more of its surface is free-form (B-spline) than the "
         "threshold says.")},
        {"reconstruct", T("Reconstruct"),
         T("Every part rebuilt as CSG from its faces: planes, cylinders... exact, free-form faces fitted (fast, light, "
         "draggable).")},
        {"tessellate", T("Tessellate"),
         T("Every part as the exact triangles of its faces, made a distance field (any free-form shape, any thin wall).")},
    };
    // (how a STEP file is read: a mesh file is its triangles, whatever the function)
    if (isStepImport(it))
    {
        auto way = menu->addMenu(T("Import as"));
        way->setToolTipsVisible(true);
        for (const Way& w : ways)
        {
            const QString func = w.func;
            auto a = way->addAction(w.title, this, [=] {
                const auto c = it["call"].toArray();
                if (c.size() != 4 || func == current || !m_support || !m_source) return;
                const QJsonObject ask{{"source", m_source()}, {"call", c}, {"func", func}};
                QString error;
                const QJsonObject made = QJsonDocument::fromJson(m_support("import_as", QString::fromUtf8(QJsonDocument(ask).toJson(QJsonDocument::Compact)), &error).toUtf8()).object();
                if (!made.contains("text"))
                {
                    QMessageBox::information(this, T("Import as"), error);
                    return;
                }
                QList<TextEdit> edits;
                edits << TextEdit{c[0].toInt() - 1, c[1].toInt(), c[2].toInt() - 1, c[3].toInt(), made["text"].toString()};
                emit(editScript(edits, "Import " + it["label"].toString() + " as " + func));
            });
            a->setCheckable(true);
            a->setChecked(func == current);
            a->setToolTip(w.tip);
        }
    }
    const QString file = it["path"].toString();
    const QString suffix = QFileInfo(file).suffix().toLower();
    // (an import of a file is a list of its parts, so its row knows its name as `list_var`; an import of one part as `var`)
    if (m_support && m_source && (it.contains("var") || it.contains("list_var")) && isMeshImport(it))
    {
        const QString var = it.contains("var") ? it["var"].toString() : it["list_var"].toString();
        auto points = menu->addAction(T("Make editable points"), this, [=] {
            const bool unitless = !(suffix == "3mf" || suffix == "glb" || suffix == "gltf" || suffix == "fbx" || suffix == "dxf");
            const QJsonObject ask{{"path", file}, {"name", var + "_points"}, {"file_units", unitless ? QJsonValue(QStringLiteral("mm")) : QJsonValue()}};
            QString error;
            const QJsonObject made = QJsonDocument::fromJson(m_support("import_editable", QString::fromUtf8(QJsonDocument(ask).toJson(QJsonDocument::Compact)), &error).toUtf8()).object();
            if (!made.contains("text"))
            {
                QMessageBox::information(this, T("Make editable points"), made.contains("reason") ? made["reason"].toString() : error);
                return;
            }
            QStringList block;
            for (const QString& line : made["text"].toString().split('\n'))
                if (!line.trimmed().startsWith("view.set_")) block << line;         // (the script's settings stay as they are)
            const QStringList now = m_source().split('\n');
            const int last = now.size() - 1;
            const int col = now.isEmpty() ? 0 : int(now.last().length());
            emit(editScript({TextEdit{last, col, last, col, "\n" + block.join('\n')}}, "Make editable points of " + var));
        });
        points->setToolTip(T("A body of points of this mesh below the import: every corner is a point in the script, with its gizmo"));
    }
    menu->addSeparator();
    menu->addAction(T("Reimport the file"), this, [=] { reimport(it); });
    menu->addAction(T("Reset"), this, [=] { resetImport(it, true); });
    menu->addAction(T("Delete from script"), this, [=] { deleteItem(it); });
    menu->popup(global);
}

void ScenePanel::reimport(const QJsonObject& it)
{
    if (deferItems({it}, T("importing the file again"), [this](const QList<QJsonObject>& f) { reimport(f[0]); })) return;
    QList<TextEdit> edits;
    if (reimportEdit(it, edits)) emit(editScript(edits, "Reimport " + it["label"].toString()));
}

bool ScenePanel::reimportEdit(const QJsonObject& it, QList<TextEdit>& edits)
{
    // Works on the statement's current text, not on the last analysis of
    // the script: that is stale while a reimport is still running (or
    // after an error), and must never lead to a second "rev=" argument
    const int a = it["line"].toInt() - 1, b = it["end_line"].toInt() - 1;
    QStringList lines;
    for (int L=a; L <= b; ++L) lines << lineText(L);
    const QString text = lines.join('\n');

    static const QRegularExpression revRe(R"((,\s*)?\brev\s*=\s*(\d+))");
    QList<QRegularExpressionMatch> found;
    for (auto m = revRe.globalMatch(text); m.hasNext(); ) found << m.next();

    QString updated = text;
    if (!found.isEmpty())
    {
        int rev = 0;
        for (const auto& m : found) rev = std::max(rev, m.captured(2).toInt());
        // Bump the first; drop any repeats (from older versions)
        for (int k=found.size() - 1; k >= 1; --k)
        {
            updated.remove(found[k].capturedStart(0), found[k].capturedLength(0));
        }
        updated.replace(found[0].capturedStart(2), found[0].capturedLength(2),
                        QString::number(rev + 1));
    }
    else
    {
        const QString func = it["func"].toString();
        const auto m = QRegularExpression("\\b" + QRegularExpression::escape(func) + "\\s*\\(")
                           .match(text);
        const int close = m.hasMatch() ? matchingParen(text, m.capturedEnd(0) - 1) : -1;
        if (close < 0) return false;
        // Keep a trailing comma tidy: f(a, ) -> f(a, rev=1)
        int k = close - 1;
        while (k >= 0 && text[k].isSpace()) --k;
        const bool comma = k >= 0 && text[k] == ',';
        const bool empty = k >= 0 && text[k] == '(';
        updated.insert(close, (comma || empty) ? "rev=1" : ", rev=1");
    }
    if (updated == text) return false;
    edits << TextEdit{a, 0, b, int(lines.last().size()), updated};
    return true;
}

QStringList ScenePanel::visibleRoiExprs(int skipImportLine, int* endLine) const
{
    QStringList exprs;
    for (const auto v : m_scene["items"].toArray())
    {
        const auto it = v.toObject();
        if (!it["visible"].toBool() || it["failed"].toBool()) continue;
        if (skipImportLine > 0 && it["part_of"].toInt() == skipImportLine) continue;
        if (it.contains("roi_expr")) exprs << it["roi_expr"].toString();
        else if (it.contains("bounds")) exprs << boxLiteral(it["bounds"].toArray());
        else continue;
        if (endLine) *endLine = std::max(*endLine, it["end_line"].toInt());
    }
    exprs.removeDuplicates();
    return exprs;
}

bool ScenePanel::roiEdits(const QJsonObject& it, QList<TextEdit>& edits) const
{
    const auto settings = m_scene["settings"].toObject();
    // roi() of the model's name when it has one, else of its box, so the
    // automatic resolution below can follow either
    QString expr = it["roi_expr"].toString();
    if (expr.isEmpty() && it.contains("bounds"))
    {
        expr = boxLiteral(it["bounds"].toArray());
    }
    if (expr.isEmpty())
    {
        return false;
    }
    // (auto_scale stays as the call has it; a call that is written is written with auto_scale=True, the default, in plain sight)
    QString autoText = ", auto_scale=True";
    if (settings.contains("set_bounds"))
    {
        static const QRegularExpression autoArg(R"((\s*,\s*auto_scale\s*=\s*\w+)\s*\)$)");
        const auto had = autoArg.match(spanText(settings["set_bounds"].toObject()["span"].toArray()));
        if (had.hasMatch()) autoText = had.captured(1);
    }
    const QString boundsStmt = "view.set_bounds(*roi(" + expr + ")" + autoText + ")";

    const int after = it["end_line"].toInt() - 1;
    if (settings.contains("set_bounds"))
    {
        const auto s = settings["set_bounds"].toObject()["span"].toArray();
        if (spanText(s) != boundsStmt)
        {
            edits << TextEdit{s[0].toInt() - 1, s[1].toInt(), s[2].toInt() - 1, s[3].toInt(), boundsStmt};
        }
    }
    else
    {
        const QString t = lineText(after);
        edits << TextEdit{after, int(t.size()), after, int(t.size()), "\n" + boundsStmt};
    }
    if (!expr.isEmpty())
    {
        const QString resStmt = "view.set_resolution(roi_resolution(" + expr + "))";
        if (!settings.contains("set_resolution"))
        {
            const QString t = lineText(after);
            edits << TextEdit{after, int(t.size()), after, int(t.size()), "\n" + resStmt};
            if (!m_scene["has_roi_resolution"].toBool()) addImportIfMissing(edits, "roi_resolution");
        }
        else
        {
            // An automatic resolution follows the new region; a number
            // typed by hand is left alone
            const auto s = settings["set_resolution"].toObject()["span"].toArray();
            const QString cur = spanText(s);
            if (cur.contains("roi_resolution(") && cur != resStmt)
            {
                edits << TextEdit{s[0].toInt() - 1, s[1].toInt(), s[2].toInt() - 1, s[3].toInt(), resStmt};
            }
        }
    }
    if (!edits.isEmpty() && !m_scene["has_roi"].toBool())
    {
        addImportIfMissing(edits, "roi");
    }
    return true;
}

QString ScenePanel::spanText(const QJsonArray& s) const
{
    if (s.size() != 4) return QString();
    const int l0 = s[0].toInt() - 1, c0 = s[1].toInt();
    const int l1 = s[2].toInt() - 1, c1 = s[3].toInt();
    if (l0 == l1) return lineText(l0).mid(c0, c1 - c0);
    QString out = lineText(l0).mid(c0);
    for (int l = l0 + 1; l < l1; ++l) out += "\n" + lineText(l);
    return out + "\n" + lineText(l1).left(c1);
}

void ScenePanel::showPart(const QJsonObject& imp, int part, bool select)
{
    if (deferItems({imp}, T("showing the part"), [this, part, select](const QList<QJsonObject>& f) { showPart(f[0], part, select); })) return;
    const auto parts = imp["parts"].toArray();
    if (part < 0 || part >= parts.size() || !parts[part].toObject()["ok"].toBool())
    {
        return;
    }
    if (imp.contains("index"))
    {
        // The part in use is the statement's own shape; others are added
        if (imp["index"].toInt() == part) toggleVisible(imp);
        else showOtherPart(imp, part);
        return;
    }
    const auto p = parts[part].toObject();
    if (p.contains("var"))
    {
        // Already bound: toggle that variable's item
        const auto o = itemForVar(p["var"].toString());
        if (!o.isEmpty()) toggleVisible(o);
        return;
    }
    const QString list = imp["list_var"].toString();
    const QString name = uniqueName(list + "_" + QString::number(part));
    const int L = imp["end_line"].toInt() - 1;
    const QString t = lineText(L);
    QList<TextEdit> edits;
    edits << TextEdit{L, int(t.size()), L, int(t.size()),
                      QString("\n%1 = %2[%3][0]\n%1").arg(name).arg(list).arg(part)};
    if (select)
    {
        m_selectNew = name;             // (it is a model of the script now, and the selected one: ready to be dragged)
        m_selectNewTries = 0;
    }
    emit(editScript(edits, "Add part " + QString::number(part)));
}

void ScenePanel::switchPart(const QJsonObject& imp, int part)
{
    if (deferItems({imp}, T("using the part"), [this, part](const QList<QJsonObject>& f) { switchPart(f[0], part); })) return;
    if (!imp.contains("index_span")) return;
    const auto s = imp["index_span"].toArray();
    QList<TextEdit> edits;
    edits << TextEdit{s[0].toInt() - 1, s[1].toInt(), s[2].toInt() - 1, s[3].toInt(),
                      QString::number(part)};
    emit(editScript(edits, "Use part " + QString::number(part)));
}

void ScenePanel::focusOn(const QJsonObject& it)
{
    // (a point is not drawn, and its box is a few pixels wide: the camera would go in until nothing else is in view.  A symmetry is the same: it draws its planes and nothing else, its box is
    // the few millimetres round its centre, and a click on its row took the camera in on that and left the model out of the picture)
    if (it["type"].toString() == "point" || symmetryModel(it)) return;
    if (it.contains("bounds"))
    {
        const auto b = it["bounds"].toArray();
        const auto lo = b[0].toArray(), hi = b[1].toArray();
        emit(focusRequested(QVector3D(lo[0].toDouble(), lo[1].toDouble(), lo[2].toDouble()),
                            QVector3D(hi[0].toDouble(), hi[1].toDouble(), hi[2].toDouble()),
                            linesOf(it)));
    }
    else
    {
        emit(focusRequested(QVector3D(), QVector3D(), linesOf(it)));
    }
}

void ScenePanel::expandTo(QTreeWidgetItem* row)
{
    // (a row inside a collapsed model is shown by opening the models it is inside)
    for (auto p = row ? row->parent() : nullptr; p; p = p->parent())
    {
        if (!p->isExpanded()) p->setExpanded(true);
    }
}

void ScenePanel::select(QTreeWidgetItem* row, bool focus)
{
    if (!row) return;
    auto light = [this](const QList<int>& own)
    {
        QList<int> madeOf;
        const QList<int> lit = withParts(own, &madeOf);
        emit(highlightLines(lit, madeOf));
    };
    m_selectedKey = row->data(COL_NAME, ROLE_KEY).toString();
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    if ((it["type"].toString() == "point" || it["callee"].toString() == "point") && it.contains("var") && !it["var"].toString().isEmpty()) m_lastPointVar = it["var"].toString();

    if (type == "setting" || type == "section")
    {
        // A number the row stands for (the resolution, the quality or the region of the render settings, the resolution of a model of its own) is selected in the code, ready to be
        // replaced by typing -- as a variable's is, and as an argument's: the value is marked for replacement
        const auto chosen = it["select"].toArray();
        if (type == "setting" && chosen.size() >= 4)
        {
            emit(spanRequested(chosen[0].toInt() - 1, chosen[1].toInt(), chosen[2].toInt() - 1, chosen[3].toInt()));
            emit(highlightLines({}));
            return;
        }
        const int line = row->data(COL_NAME, ROLE_LINE).toInt();
        if (line >= 0) emit(goToLine(line));
        emit(highlightLines({}));
        return;
    }
    if (type == "settings")
    {
        emit(highlightLines({}));
        return;
    }
    if (type == "bcgroup")
    {
        // (the conditions of a simulation: the code shows the simulation's call; nothing is carried to the view)
        emit(goToLine(it["line"].toInt() - 1));
        emit(highlightLines(linesOf(it)));
        return;
    }
    if (type == "python")
    {
        // (plain Python: the code editor shows it; nothing is carried to the view)
        emit(goToLine(it["line"].toInt() - 1));
        emit(highlightLines({}));
        return;
    }
    if (type == "pychild")
    {
        // (a name, a statement or a branch inside a block: selected in the code, ready to be replaced by typing -- the tree cannot change it)
        const auto span = it["span"].toArray();
        if (span.size() >= 4)
        {
            emit(spanRequested(span[0].toInt() - 1, span[1].toInt(), span[2].toInt() - 1, span[3].toInt()));
            emit(highlightLines({}));
            return;
        }
        emit(goToLine(it["line"].toInt() - 1));
        emit(highlightLines({}));
        return;
    }
    if (type == "hole")
    {
        // (the three dots in the code, selected: what goes there is written in the code editor)
        const auto holes = it["holes"].toArray();
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        if (k >= 0 && k < holes.size())
        {
            const auto span = holes[k].toObject()["span"].toArray();
            if (span.size() >= 2)
            {
                emit(placeholderRequested(span[0].toInt() - 1, span[1].toInt()));
                emit(highlightLines({}));
                return;
            }
        }
    }
    if (type == "arg")
    {
        // (the argument's value in the code, selected: it is replaced by typing, as a placeholder is)
        const auto args = it["args"].toArray();
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        if (k >= 0 && k < args.size())
        {
            // (a number written as var(5), the draggable form, selects the number inside it: typing another keeps the var -- var(9) -- instead of replacing the whole call)
            const auto chosen = args[k].toObject();
            // (a placement argument that is not written: it is, with the others of the gizmo, and then selected)
            if (chosen["points_position"].toBool())
            {
                writeBodyPosition(it);
                return;
            }
            if (chosen["default"].toBool())
            {
                writePlacement(it, chosen["param"].toString());
                return;
            }
            const auto span = chosen["select"].toArray().size() >= 4 ? chosen["select"].toArray() : chosen["span"].toArray();
            if (span.size() >= 4)
            {
                emit(spanRequested(span[0].toInt() - 1, span[1].toInt(), span[2].toInt() - 1, span[3].toInt()));
                emit(highlightLines({}));
                return;
            }
        }
    }
    if (type == "part")
    {
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        const auto p = it["parts"].toArray()[k].toObject();
        // Jump to the statement binding the part, else to the import
        int line = it["line"].toInt() - 1;
        QList<int> lines;
        for (const auto v : m_scene["items"].toArray())
        {
            const auto o = v.toObject();
            if (p.contains("var") && o["var"].toString() == p["var"].toString() &&
                o["kind"].toString() != "import")
            {
                line = o["line"].toInt() - 1;
                lines = linesOf(o);
            }
        }
        if (it.contains("index") && it["index"].toInt() == k) lines = linesOf(it);
        emit(goToLine(line));
        light(lines);
        if (focus)
        {
            const auto b = p["bounds"].toArray();
            if (b.size() == 2)
            {
                const auto lo = b[0].toArray(), hi = b[1].toArray();
                emit(focusRequested(QVector3D(lo[0].toDouble(), lo[1].toDouble(), lo[2].toDouble()),
                                    QVector3D(hi[0].toDouble(), hi[1].toDouble(), hi[2].toDouble()),
                                    lines));
            }
        }
        return;
    }
    if (type == "dep")
    {
        // A shadow stays selected itself (the delete button and D take its reference out of the call): the code shows the
        // call it is in, and the model it stands for is lit up
        const QJsonObject ref = itemBefore(row->data(COL_NAME, ROLE_PART).toString(), it["line"].toInt());
        emit(goToLine(it["line"].toInt() - 1));
        light(ref.isEmpty() ? QList<int>() : linesOf(ref));
        if (focus && !ref.isEmpty()) focusOn(ref);
        return;
    }
    emit(goToLine(it["line"].toInt() - 1));
    light(linesOf(it));
    if (focus)
    {
        focusOn(it);
    }
}

void ScenePanel::onItemClicked(QTreeWidgetItem* row, int column)
{
    const Qt::KeyboardModifiers mods = m_clickMods;
    m_clickMods = Qt::NoModifier;
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    // (a click on the eye or the lock changes that row's button at once: the script that answers it may take a while to run
    // again, and nothing else in the tree changes)
    auto flipEye = [&](QTreeWidgetItem* r) {
        const bool now = !r->data(COL_EYE, Qt::UserRole).toBool();
        r->setData(COL_EYE, Qt::UserRole, now);
        r->setIcon(COL_EYE, eyeIcon(now));
        r->setToolTip(COL_EYE, now ? T("Hide") : T("Show"));
        if (now) r->setData(COL_NAME, Qt::ForegroundRole, QVariant());
        else r->setForeground(COL_NAME, kDim);
    };
    if (column == COL_EYE && !row->icon(COL_EYE).isNull())
    {
        if (type == "part")
        {
            const int k = row->data(COL_NAME, ROLE_PART).toInt();
            const auto p = it["parts"].toArray()[k].toObject();
            // (a part that is a model of the script is shown or hidden; one that is not is added to the script)
            const bool toggles = p.contains("var") || (it.contains("index") && it["index"].toInt() == k);
            showPart(it, k);
            if (toggles) flipEye(row);
        }
        else if (it["kind"].toString() == "import" && it.contains("parts"))
        {
            const bool hide = row->data(COL_EYE, Qt::UserRole).toBool();
            flipEye(row);
            const auto importParts = it["parts"].toArray();
            const int importCurrent = it.contains("index") ? it["index"].toInt() : -1;
            for (int k = 0; k < importParts.size(); ++k)
            {
                const QJsonObject p = importParts[k].toObject();
                if (!p["ok"].toBool()) continue;
                const QJsonObject boundPart = p.contains("var") ? itemForVar(p["var"].toString()) : QJsonObject();
                const bool shown = !boundPart.isEmpty() ? boundPart["visible"].toBool() : (k == importCurrent && it["visible"].toBool());
                if (shown == hide) showPart(it, k, false);
            }
            m_selectNew.clear();            // (the import row stays the selected one, as for the key)
        }
        else if (type == "bcgroup")
        {
            // "boundary conditions": every condition of the simulation is shown -- or, when they are all shown, hidden
            QList<QJsonObject> conditions;
            QSet<QString> seen;
            bool all = true;
            for (int k = 0; k < row->childCount(); ++k)
            {
                auto c = row->child(k);
                const QString ct = c->data(COL_NAME, ROLE_TYPE).toString();
                QJsonObject m;
                if (ct == "item") m = c->data(COL_NAME, ROLE_ITEM).toJsonObject();
                else if (ct == "dep")
                    m = itemBefore(c->data(COL_NAME, ROLE_PART).toString(), c->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt());
                if (!m.contains("var") || m["failed"].toBool() || (m.contains("displayable") && !m["displayable"].toBool())) continue;
                if (seen.contains(keyOf(m))) continue;
                seen.insert(keyOf(m));
                conditions << m;
                all = all && m["visible"].toBool();
            }
            if (conditions.isEmpty()) return;
            flipEye(row);
            setVisibleAll(conditions, !all);
        }
        else
        {
            // (the button first: the edit makes the tree follow it, and the rows are made again a moment later)
            flipEye(row);
            toggleVisible(it);
        }
        return;
    }
    if (column == COL_GIZMO && !row->icon(COL_GIZMO).isNull())
    {
        toggleEditMode(type == "part" ? gizmoTarget(it, row->data(COL_NAME, ROLE_PART).toInt()) : it);
        return;
    }
    if (column == COL_LOCK && !row->icon(COL_LOCK).isNull())
    {
        const QJsonObject target = type == "part" ? gizmoTarget(it, row->data(COL_NAME, ROLE_PART).toInt()) : it;
        if (target.contains("var") && m_pressedSelection.size() >= 2 &&
            m_pressedSelection.contains(row->data(COL_NAME, ROLE_KEY).toString()))
        {
            // A row that was one of several selected when its button was pressed: the button is for all of them (to lock or unlock a
            // handful of parts at once, as R does), and they stay selected
            const bool lock = !target.contains("locked");
            QList<QJsonObject> targets;
            QList<QTreeWidgetItem*> again;
            for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
            {
                if (!m_pressedSelection.contains((*i)->data(COL_NAME, ROLE_KEY).toString())) continue;
                QJsonObject model = modelOfRow(*i);
                if (model.isEmpty() || !model.contains("var") || model["kind"].toString() == "display") continue;
                targets << model;
                again << *i;
                QJsonObject now = model;
                if (lock) now["locked"] = QJsonObject();
                else now.remove("locked");
                setLockButton(*i, now);
            }
            for (auto r : again) m_tree->setCurrentItem(r, 0, QItemSelectionModel::Select | QItemSelectionModel::Rows);
            m_pressedSelection.clear();
            applyLock(targets, lock);
            return;
        }
        if (target.contains("var") && target["kind"].toString() != "display")
        {
            QJsonObject now = target;
            if (now.contains("locked")) now.remove("locked");
            else now["locked"] = QJsonObject();
            setLockButton(row, now);
        }
        toggleLock(target);
        return;
    }
    if (column == COL_CACHE && !row->icon(COL_CACHE).isNull())
    {
        const QJsonObject target = type == "part" ? gizmoTarget(it, row->data(COL_NAME, ROLE_PART).toInt()) : it;
        if (target.contains("var") && target["kind"].toString() != "display")
        {
            QJsonObject now = target;
            if (now.contains("cache_off")) now.remove("cache_off");
            else now["cache_off"] = QJsonObject();
            setCacheButton(row, now);
        }
        toggleCache(target);
        return;
    }
    if (column == COL_DELETE && !row->icon(COL_DELETE).isNull())
    {
        deleteRow(row);
        return;
    }
    if (column == COL_RESET && !row->icon(COL_RESET).isNull())
    {
        if (type == "part") reimportPart(it, row->data(COL_NAME, ROLE_PART).toInt());
        else resetImport(it, !qEnvironmentVariableIsSet("FIELDES_AUTOMATION"));
        return;
    }
    if (column == COL_ACTION && !row->icon(COL_ACTION).isNull())
    {
        if (it["kind"].toString() == "import") reimport(it);
        return;
    }
    if (type == "setting" && row->data(COL_NAME, ROLE_KEY).toString() == "setting:auto_scale")
    {
        toggleAutoScale();
        return;
    }
    if (mods & (Qt::ControlModifier | Qt::ShiftModifier))
    {
        if (column == COL_NAME && row->isSelected()) showClicked(row);
        return;
    }
    if (column == COL_NAME) showClicked(row);
    select(row, true);
}

void ScenePanel::showClicked(QTreeWidgetItem* row)
{
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    QJsonObject clicked;
    if (type == "item") clicked = it;
    else if (type == "dep") clicked = itemForVar(row->data(COL_NAME, ROLE_PART).toString());
    else if (type == "part")
    {
        const auto p = it["parts"].toArray()[row->data(COL_NAME, ROLE_PART).toInt()].toObject();
        if (p.contains("var")) clicked = itemForVar(p["var"].toString());
    }
    if (clicked.contains("var") && clicked["kind"].toString() == "shape" && !clicked["visible"].toBool() && !clicked["failed"].toBool() && clicked["type"].toString() != "field" &&
        (!clicked.contains("displayable") || clicked["displayable"].toBool()))
        toggleVisible(clicked);                 // (the rows are made again a moment later, not inside this click: `row` stays good, see editFollowed)
}

void ScenePanel::onItemDoubleClicked(QTreeWidgetItem* row, int column)
{
    if (column != COL_NAME) return;
    if (row->data(COL_NAME, ROLE_TYPE).toString() == "part")
    {
        const auto imp = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        if (imp.contains("index")) switchPart(imp, k);      // use this part instead
        else showPart(imp, k);
    }
}

void ScenePanel::onContextMenu(const QPoint& pos)
{
    // A right-click opens the menu of the viewport: the one a right-click on the model of the row opens there (the model
    // of a shadow row, or of a part of an import, is that model), and in the empty space under the rows the menu of empty
    // space.  Everything else the old menu did has its own key or button on the row
    const QPoint global = m_tree->viewport()->mapToGlobal(pos);
    auto row = m_tree->itemAt(pos);
    if (!row)
    {
        emit menuRequested(-1, global);
        return;
    }
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    QJsonObject model = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    if (type == "dep")
    {
        model = itemForVar(row->data(COL_NAME, ROLE_PART).toString());
    }
    else if (type == "part")
    {
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        const auto p = model["parts"].toArray()[k].toObject();
        if (p.contains("var") && !itemForVar(p["var"].toString()).isEmpty()) model = itemForVar(p["var"].toString());
        else
        {
            // A part that is not in the script yet has no model to make a menu of: it can be added (it is then a model like
            // any other, with its menu and its place in the tree), or read from the file again
            const QJsonObject imp = model;
            auto menu = new QMenu(this);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            menu->setToolTipsVisible(true);
            auto add = menu->addAction(imp.contains("index") ? T("Use this part") : T("Add to script"), this, [=] {
                if (imp.contains("index")) switchPart(imp, k);
                else showPart(imp, k);
            });
            add->setEnabled(p["ok"].toBool());
            add->setToolTip(imp.contains("index") ? T("The import statement takes this part instead")
                                                  : T("Writes `name = %1[%2][0]` and shows it: a model like any other")
                                                        .arg(imp["list_var"].toString()).arg(k));
            if (isStepImport(imp) && p["ok"].toBool())
                menu->addAction(T("Reimport this part"), this, [=] { reimportPart(imp, k); });
            menu->popup(global);
            return;
        }
    }
    else if (type != "item") return;
    if (!model.isEmpty() && model["kind"].toString() == "import" && (isStepImport(model) || isMeshImport(model)))
    {
        importMenu(model, global);
        return;
    }
    if (model.isEmpty() || model["failed"].toBool() || model["kind"].toString() == "failed") return;
    if (!model.contains("var") && model["kind"].toString() != "display") return;       // (the render settings and the like)
    emit menuRequested(model["line"].toInt() - 1, global);
}

bool ScenePanel::modelAtLine(int line0, QVector3D* centre) const
{
    QJsonObject model;
    QString source;
    int after = 0;
    if (!resolveModel(line0, &model, &source, &after)) return false;
    if (centre)
    {
        const auto b = model["bounds"].toArray();
        *centre = b.size() == 2
            ? QVector3D(float((b[0].toArray()[0].toDouble() + b[1].toArray()[0].toDouble()) / 2),
                        float((b[0].toArray()[1].toDouble() + b[1].toArray()[1].toDouble()) / 2),
                        float((b[0].toArray()[2].toDouble() + b[1].toArray()[2].toDouble()) / 2))
            : QVector3D();
    }
    return true;
}

QString ScenePanel::varAtLine(int line0) const
{
    QJsonObject model;
    QString source;
    int after = 0;
    if (!resolveModel(line0, &model, &source, &after)) return QString();
    return model["var"].toString();
}

QStringList ScenePanel::exportsAtLine(int line0) const
{
    QJsonObject model;
    QString source;
    int after = 0;
    QStringList out;
    if (!resolveModel(line0, &model, &source, &after)) return out;
    for (const auto v : model["exports"].toArray()) out << v.toString();
    return out;
}

void ScenePanel::requestExport(int line0, const QString& kind, const QString& ext)
{
    const QString var = varAtLine(line0);
    if (var.isEmpty())
    {
        notify(T("Give the model a name first: only a variable of the script is exported (its row has a button for it)."));
        return;
    }
    emit(exportRequested(var, kind, ext));
}

QJsonObject ScenePanel::atDrawnMiddle(const QJsonObject& item) const
{
    QJsonObject out = item;
    QJsonObject pl = item["placement"].toObject();
    QVector3D middle;
    if (pl["place"].toArray().size() == 3 && m_drawnMiddle && m_drawnMiddle([this, &item](int line0) { return ownsLine(item, line0); }, middle))
    {
        auto tidy = [](float v) { return std::round(double(v) * 1e5) / 1e5; };
        pl["place"] = QJsonArray{tidy(middle.x()), tidy(middle.y()), tidy(middle.z())};
        out["placement"] = pl;
    }
    return out;
}

QString ScenePanel::typeAtLine(int line0) const
{
    QJsonObject model;
    QString source;
    int after = 0;
    if (!resolveModel(line0, &model, &source, &after)) return QString();
    return model["type"].toString();
}

bool ScenePanel::describeModel(const QJsonObject& target, QString* source, int* after) const
{
    if (target.isEmpty()) return false;
    int aft = target["end_line"].toInt() - 1;
    QString src;
    if (target.contains("var"))
    {
        src = target["var"].toString();
        // (the lines that go on making the model after its statement: what a new statement under it has to stay below -- the numbers that
        // drag it, its gizmo, its lock: `c = lock(c)` is the model that is used, not the one before it)
        for (const char* key : {"handles", "gizmo", "locked"})
        {
            if (target.contains(key)) aft = std::max(aft, target[key].toObject()["end_line"].toInt() - 1);
        }
    }
    else
    {
        // (an expression: its own text goes into the call)
        const auto span = target["span"].toArray();
        if (span.size() == 4) src = spanText(span);
        else
        {
            QStringList parts;
            for (int L = target["line"].toInt() - 1; L <= target["end_line"].toInt() - 1; ++L) parts << lineText(L).trimmed();
            src = parts.join(' ');
        }
        src = src.trimmed();
    }
    if (src.isEmpty()) return false;
    *source = src;
    *after = aft;
    return true;
}

bool ScenePanel::ownsLine(const QJsonObject& o, int line0) const
{
    // A model's own lines: the line that displays it (what a click in the viewport gives), its statement, and the lines that make
    // it draggable (handles, gizmo) -- what a click in the text editor or in the model tree gives is one of those
    if (linesOf(o).contains(line0)) return true;
    if (line0 >= o["line"].toInt() - 1 && line0 <= o["end_line"].toInt() - 1) return true;
    for (const char* key : {"handles", "gizmo"})
    {
        if (!o.contains(key)) continue;
        const auto block = o[key].toObject();
        const int first = block.contains("line") ? block["line"].toInt() - 1 : block["end_line"].toInt() - 1;
        if (line0 >= first && line0 <= block["end_line"].toInt() - 1) return true;
    }
    return false;
}

bool ScenePanel::resolveModel(int line0, QJsonObject* model, QString* source, int* after) const
{
    // The model that is displayed on that line: a variable (the shape, a part of an import) or an expression
    QJsonObject target;
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["failed"].toBool() || o["kind"].toString() == "failed") continue;
        if (ownsLine(o, line0) && (o.contains("var") || o["kind"].toString() == "display"))
        {
            target = o;
            break;
        }
    }
    if (!describeModel(target, source, after)) return false;
    *model = target;
    return true;
}

// "Custom resolution" from a model's menu: the line that gives the model a resolution of its own goes under its definition (and under the
// other lines that edit it), with the scene's resolution as its number, so that nothing changes until the number is typed over
void ScenePanel::addCustomResolution(int line0)
{
    QJsonObject target;
    QString source;
    int after = 0;
    if (!resolveModel(line0, &target, &source, &after)) return;
    if (!target.contains("var"))
    {
        notify(T("Give the model a name first (a variable): the resolution is a line under its definition."));
        return;
    }
    const QString var = target["var"].toString();
    if (target.contains("custom_resolution"))
    {
        notify(T("%1 has a resolution of its own already: it is the row under it in the tree.").arg(var));
        return;
    }
    if (!lineIs(target["line"].toInt() - 1, var, "definition")) { refuseOutOfDate(); return; }
    // the scene's resolution, as the number to start from
    double res = m_scene["settings"].toObject()["resolution"].toObject()["value"].toDouble(0.0);
    if (!(res > 0)) res = 10.0;
    int last = target["end_line"].toInt() - 1;
    for (const char* key : {"handles", "gizmo", "locked", "cache", "cache_off"})
    {
        if (target.contains(key)) last = std::max(last, target[key].toObject()["end_line"].toInt() - 1);
    }
    const QString indent = indentOf(lineText(target["line"].toInt() - 1));
    const QString lastText = lineText(last);
    QList<TextEdit> edits;
    edits << TextEdit{last, int(lastText.size()), last, int(lastText.size()),
                      "\n" + indent + var + " = custom_resolution(" + var + ", " + QString::number(res, 'g', 3) + ")"};
    addImportIfMissing(edits, "custom_resolution", "custom_resolution");
    const QString rowKey = keyOf(target);
    m_expandState[rowKey] = true;
    m_expandSaveTimer.start();
    emit(editScript(edits, "Custom resolution " + var));
    const int newLine = last + 1;
    const int firstLine = target["line"].toInt() - 1;
    const QString lead = indent + var + " = custom_resolution(" + var + ", ";
    const QString number = QString::number(res, 'g', 3);
    const QString written = lead + number + ")";
    QTimer::singleShot(250, this, [this, newLine, firstLine, lead, number, written] {
        // (only while the line is as it was written: a number that is being typed over is not selected again.  The line is looked for in the script: the import that the edit may have put at the top
        // moved every line down by one)
        const QStringList lines = (m_source ? m_source() : QString()).split('\n');
        const int at = lines.indexOf(written);
        if (at < 0) return;
        const int shift = at - newLine;
        emit(foldRequested(firstLine + shift, false));
        emit(spanRequested(at, lead.size(), at, lead.size() + number.size()));
    });
}

void ScenePanel::addSurfaceSelection(int line0, QVector3D seed, QString mode, double angle, double radius)
{
    QJsonObject target;
    QString source;
    int after = 0;
    if (!resolveModel(line0, &target, &source, &after)) return;

    // A free name: selection_1, selection_2, ...
    const QString src = m_source ? m_source() : QString();
    QString name;
    for (int n = 1;; ++n)
    {
        name = "selection_" + QString::number(n);
        if (!QRegularExpression("\\b" + name + "\\b").match(src).hasMatch()) break;
    }
    auto num = [](double v) { return QString::number(v, 'g', 5); };
    QString call = QString("%1 = select_surface(%2, seed=(%3, %4, %5), angle=%6")
                       .arg(name, source, num(seed.x()), num(seed.y()), num(seed.z()), num(angle));
    if (mode != "flat") call += ", mode='" + mode + "'";
    if (radius > 0) call += ", radius=" + num(radius);
    call += ")";
    // (the selection holds a reference to the model -- `# shadow: name` -- and does not take it in as its own)
    if (target.contains("var")) call = markShadow(call, target["var"].toString());

    const QString indent = indentOf(lineText(target["line"].toInt() - 1));
    const QString last = lineText(after);
    QList<TextEdit> edits;
    edits << TextEdit{after, int(last.size()), after, int(last.size()),
                      "\n" + indent + call + "\n" + indent + name};
    addImportIfMissing(edits, "select_surface", "selection");
    // (the new selection is the selected model once the script has run)
    m_selectNew = name;
    m_selectNewTries = 0;
    emit(editScript(edits, "Select surface " + name));
}

QJsonObject ScenePanel::featuresNear(int line0, QVector3D point, double reach) const
{
    QJsonObject target;
    QString source;
    int after = 0;
    if (!m_support || !resolveModel(line0, &target, &source, &after) || !target.contains("var")) return QJsonObject();
    const QJsonObject request{{"var", target["var"].toString()}, {"point", QJsonArray{point.x(), point.y(), point.z()}}, {"reach", reach}};
    QString error;
    const QString text = m_support("feature_near", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    return QJsonDocument::fromJson(text.toUtf8()).object();
}

std::function<QJsonObject()> ScenePanel::featuresNearJob(int line0, QVector3D point, double reach) const
{
    QJsonObject target;
    QString source;
    int after = 0;
    if (!m_support || !resolveModel(line0, &target, &source, &after) || !target.contains("var")) return std::function<QJsonObject()>();
    const QJsonObject request{{"var", target["var"].toString()}, {"point", QJsonArray{point.x(), point.y(), point.z()}}, {"reach", reach}};
    const QString text = QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact));
    const auto support = m_support;             // (a copy: the thread does not read the panel)
    return [support, text]() {
        QString error;
        return QJsonDocument::fromJson(support("feature_near", text, &error).toUtf8()).object();
    };
}

void ScenePanel::addFeature(int line0, QVector3D click, QString kind)
{
    QJsonObject target;
    QString source;
    int after = 0;
    if (!resolveModel(line0, &target, &source, &after)) return;

    QList<QPair<QString, QJsonArray>> existing;
    QJsonArray existingJson;
    if (!source.isEmpty() && m_source)
    {
        static const QString number = R"(([-+0-9.eE]+))";
        const QRegularExpression re("^\\s*(\\w+)\\s*=\\s*edge_at\\(\\s*" + QRegularExpression::escape(source) + "\\s*,\\s*\\(\\s*" + number + "\\s*,\\s*" + number + "\\s*,\\s*" + number + "\\s*\\)",
                                    QRegularExpression::MultilineOption);
        auto found = re.globalMatch(m_source());
        while (found.hasNext())
        {
            const auto m = found.next();
            const QJsonArray at{m.captured(2).toDouble(), m.captured(3).toDouble(), m.captured(4).toDouble()};
            existing << qMakePair(m.captured(1), at);
            existingJson << at;
        }
    }

    if (kind == "edges")
    {
        if (!m_support || !target.contains("var")) return;
        const QJsonObject request{{"var", target["var"].toString()}, {"point", QJsonArray{click.x(), click.y(), click.z()}}, {"existing", existingJson}};
        QString error;
        const QJsonObject found = QJsonDocument::fromJson(m_support("connected_edges", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error).toUtf8()).object();
        const QJsonArray list = found["edges"].toArray();
        const QString here = m_source ? m_source() : QString();
        auto number = [](double v) { return QString::number(v, 'g', 5); };
        const QString margin = indentOf(lineText(target["line"].toInt() - 1));
        const QString end = lineText(after);
        QStringList made;
        QString text;
        int counter = 0;
        for (const QJsonValue& e : list)
        {
            const QJsonArray ends = e.toArray();
            if (ends.size() < 2) continue;
            const QJsonArray p = ends.at(0).toArray(), q = ends.at(1).toArray();
            if (p.size() != 3 || q.size() != 3) continue;
            QString fresh;
            for (;;)
            {
                fresh = "edge_" + QString::number(++counter);
                if (!QRegularExpression("\\b" + fresh + "\\b").match(here).hasMatch() && !made.contains(fresh)) break;
            }
            made << fresh;
            const QJsonArray at = ends.size() > 2 ? ends.at(2).toArray() : QJsonArray();         // (the place on the edge that the library tried: the middle of the chord is off the edge at an apex)
            auto coordinate = [&](int k) { return at.size() == 3 ? at.at(k).toDouble() : 0.5 * (p.at(k).toDouble() + q.at(k).toDouble()); };
            const QString one = markShadow(QString("%1 = edge_at(%2, (%3, %4, %5))").arg(fresh, source, number(coordinate(0)), number(coordinate(1)), number(coordinate(2))), target["var"].toString());
            text += "\n" + margin + one + "\n" + margin + fresh;
        }
        if (made.isEmpty())
        {
            if (found["existing"].toInt() > 0) notify(T("These edges are already in the script."));
            return;
        }
        QList<TextEdit> many;
        many << TextEdit{after, int(end.size()), after, int(end.size()), text};
        addImportIfMissing(many, "edge_at", "features");
        m_selectNew = made.first();
        m_selectNewTries = 0;
        emit(editScript(many, "Snap " + made.first()));
        return;
    }
    // An edge that is in the script already is not made again: the library says whether the edge under the click is the one of a statement
    if (kind == "edge" && m_support && !existing.isEmpty() && target.contains("var"))
    {
        const QJsonObject ask{{"var", target["var"].toString()}, {"point", QJsonArray{click.x(), click.y(), click.z()}}, {"existing", existingJson}};
        QString askError;
        const QJsonObject said = QJsonDocument::fromJson(m_support("edge_exists", QString::fromUtf8(QJsonDocument(ask).toJson(QJsonDocument::Compact)), &askError).toUtf8()).object();
        if (said.contains("index") && said["index"].toInt() >= 0 && said["index"].toInt() < existing.size())
        {
            notify(T("That edge is already in the script as %1.").arg(existing[said["index"].toInt()].first));
            return;
        }
    }
    const bool rounded = kind == "corner_rounded" || kind == "edge_rounded";
    const QString function = kind == "corner" || kind == "corner_rounded" ? "corner_at" : kind == "edge" ? "edge_at" : kind == "circle_center" ? "circle_center_at"
                           : kind == "face_center" ? "face_center" : "edge_point_at";
    const QString base = kind == "corner" || kind == "corner_rounded" ? "corner" : kind == "edge" ? "edge" : kind == "circle_center" ? "circle_center"
                       : kind == "face_center" ? "face_center" : "edge_point";
    // A free name: corner_1, corner_2, ...
    const QString src = m_source ? m_source() : QString();
    QString name;
    for (int n = 1;; ++n)
    {
        name = base + "_" + QString::number(n);
        if (!QRegularExpression("\\b" + name + "\\b").match(src).hasMatch()) break;
    }
    auto num = [](double v) { return QString::number(v, 'g', 5); };
    QString call = QString("%1 = %2(%3, (%4, %5, %6)%7)").arg(name, function, source, num(click.x()), num(click.y()), num(click.z()), rounded ? QString(", rounded=True") : QString());
    // (the middle of a face is the middle of the selection of the face the click is on: both in one statement)
    if (kind == "face_center")
        call = QString("%1 = face_center(select_surface(%2, (%3, %4, %5)))").arg(name, source, num(click.x()), num(click.y()), num(click.z()));
    // (what is made from a model holds a reference to it -- `# shadow: name` -- and does not take it in as its own)
    if (target.contains("var")) call = markShadow(call, target["var"].toString());

    const QString indent = indentOf(lineText(target["line"].toInt() - 1));
    const QString last = lineText(after);
    QList<TextEdit> edits;
    edits << TextEdit{after, int(last.size()), after, int(last.size()),
                      "\n" + indent + call + "\n" + indent + name};
    addImportIfMissing(edits, function, "features");
    if (kind == "face_center") addImportIfMissing(edits, "select_surface", "selection");
    // (the new point or line is the selected model once the script has run)
    m_selectNew = name;
    m_selectNewTries = 0;
    emit(editScript(edits, "Snap " + name));
}

QTreeWidgetItem* ScenePanel::rowForLine(int line0) const
{
    std::function<QTreeWidgetItem*(QTreeWidgetItem*)> find = [&](QTreeWidgetItem* r) -> QTreeWidgetItem* {
        for (int k=0; k < r->childCount(); ++k)
        {
            if (auto f = find(r->child(k))) return f;
        }
        const auto it = r->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const QString type = r->data(COL_NAME, ROLE_TYPE).toString();
        if (type == "item" && linesOf(it).contains(line0))
        {
            return r;
        }
        if (type == "part")
        {
            const auto p = it["parts"].toArray()[r->data(COL_NAME, ROLE_PART).toInt()].toObject();
            if (p.contains("var") && linesOf(itemForVar(p["var"].toString())).contains(line0))
            {
                return r;
            }
        }
        return nullptr;
    };
    for (int k=0; k < m_tree->topLevelItemCount(); ++k)
    {
        if (auto r = find(m_tree->topLevelItem(k))) return r;
    }
    return nullptr;
}

void ScenePanel::selectByLine(int line0)
{
    if (auto r = rowForLine(line0))
    {
        expandTo(r);
        m_tree->setCurrentItem(r);          // (the selection is this row alone)
        m_tree->scrollToItem(r);
        select(r, false);
    }
}

void ScenePanel::selectByClick(int line0, QVector3D at)
{
    QTreeWidgetItem* hit = rowForLine(line0);
    if (!hit) return;
    const auto drawn = [this](QTreeWidgetItem* r) {
        return r && r->data(COL_NAME, ROLE_TYPE).toString() == "item" && !linesOf(r->data(COL_NAME, ROLE_ITEM).toJsonObject()).isEmpty();
    };
    QTreeWidgetItem* top = hit;
    // (a model that is hidden is not picked through one of its parts that is shown: that would show it unasked)
    while (top->parent() && drawn(top->parent()) && top->parent()->data(COL_NAME, ROLE_ITEM).toJsonObject()["visible"].toBool()) top = top->parent();
    const auto childUnder = [&](QTreeWidgetItem* parent) -> QTreeWidgetItem* {
        QMap<QString, QTreeWidgetItem*> rows;
        QJsonArray names;
        for (int k = 0; k < parent->childCount(); ++k)
        {
            // (the models a statement is made of are rows under it in two ways: the ones it OWNS -- an operand that only it uses -- are `item` rows, the ones it uses and does not own are `dep` shadows of their rows.
            // Found by looking at the tree of a union of two shapes in a window: its children were the item rows of the sphere and the box, and the first version read only the shadows)
            QTreeWidgetItem* c = parent->child(k);
            const QString type = c->data(COL_NAME, ROLE_TYPE).toString();
            QString var;
            if (type == "dep") var = c->data(COL_NAME, ROLE_PART).toString();
            else if (type == "item") var = c->data(COL_NAME, ROLE_ITEM).toJsonObject()["var"].toString();
            else continue;
            if (var.isEmpty() || rows.contains(var)) continue;
            rows[var] = c;
            names.append(var);
        }
        if (names.isEmpty() || !m_support) return nullptr;
        QJsonObject request;
        request["op"] = "child_at";
        request["names"] = names;
        request["x"] = double(at.x());
        request["y"] = double(at.y());
        request["z"] = double(at.z());
        QString error;
        const QString answer = m_support("profile_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
        if (answer.isEmpty()) return nullptr;
        return rows.value(QJsonDocument::fromJson(answer.toUtf8()).object()["name"].toString(), nullptr);
    };
    const auto chosen = m_tree->selectedItems();
    if (chosen.size() == 1)
    {
        QTreeWidgetItem* sel = chosen.first();
        bool inside = sel == top;
        for (QTreeWidgetItem* p = sel->parent(); p && !inside; p = p->parent()) inside = p == top;
        if (inside)
        {
            // (the part under the click among the parts of the selected model; a model made of nothing -- a sphere that is selected already -- or one none of whose parts is under the click looks among the
            // parts of the model it is part of, one level up at a time, down to the top one: a union of a sphere and a box, the sphere selected, a click on the box selects the box)
            QTreeWidgetItem* target = nullptr;
            for (QTreeWidgetItem* p = sel; p && !target; p = p->parent())
            {
                target = childUnder(p);
                if (p == top) break;
            }
            if (target && target != sel)
            {
                expandTo(target);
                m_tree->setCurrentItem(target);
                m_tree->scrollToItem(target);
                showClicked(target);            // (a part that is not drawn on its own is shown, so that what is selected is seen and has its gizmo)
                select(target, false);
            }
            const QJsonObject selItem = sel->data(COL_NAME, ROLE_ITEM).toJsonObject();
            const bool aPoint = selItem["type"].toString() == "point" || selItem["callee"].toString() == "point";
            if (target || !aPoint) return;      // (nothing else of it under the click: it stays the one that is selected)
        }
    }
    expandTo(top);
    m_tree->setCurrentItem(top);
    m_tree->scrollToItem(top);
    select(top, false);
}

bool ScenePanel::canSelectUp() const
{
    return !m_tree->selectedItems().isEmpty();
}

bool ScenePanel::selectUp()
{
    const auto chosen = m_tree->selectedItems();
    if (chosen.isEmpty()) return false;
    QTreeWidgetItem* parent = chosen.first()->parent();
    const QString type = parent ? parent->data(COL_NAME, ROLE_TYPE).toString() : QString();
    if (parent && type == "item")
    {
        expandTo(parent);
        m_tree->setCurrentItem(parent);          // (the selection is this row alone)
        m_tree->scrollToItem(parent);
        select(parent, false);
        return true;
    }
    clearSelection();
    return true;
}

void ScenePanel::selectFieldKey(const QString& key, bool toggle)
{
    int line0 = -1;
    if (key.startsWith("line:")) line0 = key.mid(5).toInt() - 1;
    else
    {
        // (a field that is in the scene is shown: the line that displays it is the one that selects its row)
        const QJsonObject it = itemForVar(key);
        if (it.contains("display_line")) line0 = it["display_line"].toInt() - 1;
    }
    if (line0 < 0) return;
    if (toggle) toggleByLine(line0);
    else selectByLine(line0);
}

void ScenePanel::editPoints(const QString& op, int line0, const QVector3D& press, const QVector3D& at, int index, const QList<int>& indices, const QList<QVector3D>& places)
{
    if (!m_support || !m_source)
    {
        emit(pointEditDone(-1));
        return;
    }
    if (op == "mesh_corners_set" && !m_cornerSetsReplaying && !m_cornerSetsWaiting.isEmpty())
    {
        m_cornerSetsWaiting.append(PendingCornerSet{line0, indices, places});
        scheduleCornerSets();
        return;
    }
    QJsonObject request;
    request["op"] = op;
    request["source"] = m_source();
    request["line"] = line0 + 1;
    request["x"] = double(at.x());
    request["y"] = double(at.y());
    request["z"] = double(at.z());
    request["px"] = double(press.x());
    request["py"] = double(press.y());
    request["pz"] = double(press.z());
    if (index >= 0) request["index"] = index;
    if (!indices.isEmpty())
    {
        QJsonArray several;
        for (int i : indices) several.append(i);
        request["indices"] = several;
    }
    if (!places.isEmpty())
    {
        QJsonArray where;
        for (const QVector3D& p : places) where.append(QJsonArray{double(p.x()), double(p.y()), double(p.z())});
        request["positions"] = where;
    }
    if (op == "insert" && !m_lastPointVar.isEmpty()) request["style_of"] = m_lastPointVar;          // (the new point is of the type of the point he used last: see profile_edit._insert_morph)
    QString error;
    const QString answer = m_support("profile_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    if (answer.isEmpty() && op == "mesh_corners_set" && m_cornerSetsTries < 120)
    {
        if (!m_cornerSetsReplaying) m_cornerSetsWaiting.append(PendingCornerSet{line0, indices, places});
        m_cornerSetsFailed = true;
        scheduleCornerSets();
        return;
    }
    if (answer.isEmpty())
    {
        notify(error.isEmpty() ? T("The points could not be edited") : error);
        emit(pointEditDone(-1));
        return;
    }
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    QList<TextEdit> edits;
    for (const auto v : doc["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (edits.isEmpty())
    {
        emit(pointEditDone(-1));
        return;
    }
    const QString name = doc["name"].toString();
    if (op == "insert" && !name.isEmpty())
    {
        m_selectNew = name;                      // (the new point is selected once the script has run: its gizmo is there to drag)
        m_selectNewTries = 0;
    }
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, doc["label"].toString()));
    emit(pointEditDone(op == "insert" ? doc["line"].toInt(-1) : -1));
}

void ScenePanel::scheduleCornerSets()
{
    if (m_cornerSetsScheduled) return;
    m_cornerSetsScheduled = true;
    QTimer::singleShot(250, this, [this] { replayCornerSets(); });
}

void ScenePanel::replayCornerSets()
{
    m_cornerSetsScheduled = false;
    m_cornerSetsReplaying = true;
    while (!m_cornerSetsWaiting.isEmpty())
    {
        const PendingCornerSet first = m_cornerSetsWaiting.first();
        m_cornerSetsFailed = false;
        editPoints("mesh_corners_set", first.line0, QVector3D(), QVector3D(), first.indices.value(0, -1), first.indices, first.places);
        if (m_cornerSetsFailed)
        {
            ++m_cornerSetsTries;          // (the first one stays first: the next try is in 250 ms)
            break;
        }
        m_cornerSetsWaiting.removeFirst();
        m_cornerSetsTries = 0;
    }
    m_cornerSetsReplaying = false;
    if (!m_cornerSetsWaiting.isEmpty()) scheduleCornerSets();
}

void ScenePanel::selectFieldKeys(const QStringList& keys, bool add)
{
    QList<int> lines;
    for (const QString& key : keys)
    {
        int line0 = -1;
        if (key.startsWith("line:")) line0 = key.mid(5).toInt() - 1;
        else
        {
            const QJsonObject it = itemForVar(key);
            if (it.contains("display_line")) line0 = it["display_line"].toInt() - 1;
        }
        if (line0 >= 0 && !lines.contains(line0)) lines << line0;
    }
    if (!lines.isEmpty()) selectLines(lines, add);
}

void ScenePanel::toggleByLine(int line0)
{
    auto r = rowForLine(line0);
    if (!r) return;
    expandTo(r);
    // (the row joins the selection, or leaves it; the others stay as they are)
    m_tree->setCurrentItem(r, 0, QItemSelectionModel::Toggle | QItemSelectionModel::Rows);
    m_tree->scrollToItem(r);
    if (r->isSelected()) m_selectedKey = r->data(COL_NAME, ROLE_KEY).toString();
}

void ScenePanel::selectLines(QList<int> lines0, bool add)
{
    if (!add) m_tree->clearSelection();
    QTreeWidgetItem* last = nullptr;
    for (int line0 : lines0)
    {
        if (auto r = rowForLine(line0))
        {
            expandTo(r);
            m_tree->setCurrentItem(r, 0, QItemSelectionModel::Select | QItemSelectionModel::Rows);
            last = r;
        }
    }
    if (last)
    {
        m_selectedKey = last->data(COL_NAME, ROLE_KEY).toString();
        m_tree->scrollToItem(last);
    }
}

QList<int> ScenePanel::rowLines(QTreeWidgetItem* row) const
{
    // The lines that show a row's model (as select() lights them up)
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    QList<int> out;
    if (type == "item") out = linesOf(it);
    else if (type == "dep")
    {
        const QJsonObject ref = itemBefore(row->data(COL_NAME, ROLE_PART).toString(), it["line"].toInt());
        if (!ref.isEmpty()) out = linesOf(ref);
    }
    else if (type == "part")
    {
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        const auto p = it["parts"].toArray()[k].toObject();
        if (p.contains("var"))
        {
            for (const auto v : m_scene["items"].toArray())
            {
                const auto o = v.toObject();
                if (o["var"].toString() == p["var"].toString() && o["kind"].toString() != "import") out << linesOf(o);
            }
        }
        if (it.contains("index") && it["index"].toInt() == k) out << linesOf(it);
    }
    return out;
}

QList<int> ScenePanel::withParts(const QList<int>& lines, QList<int>* madeOf) const
{
    QList<int> out = lines;
    const QJsonArray items = m_scene["items"].toArray();
    for (int round = 0; round < 6; ++round)
    {
        bool grew = false;
        for (const auto v : items)
        {
            const auto o = v.toObject();
            // (the models its statement is given -- `character([spine, head, arm, ...])`, `union(a, b)` -- and the parts a list import has)
            QStringList names;
            for (const auto iv : o["inputs"].toArray()) names << iv.toObject()["name"].toString();
            const int inputs = names.size();
            for (const auto p : o["parts"].toArray()) names << p.toObject()["var"].toString();
            if (names.isEmpty()) continue;
            bool lit = false, below = true;
            for (int l : linesOf(o)) if (out.contains(l)) { lit = true; if (!madeOf || !madeOf->contains(l)) below = false; }
            if (!lit) continue;
            for (int n = 0; n < names.size(); ++n)
            {
                const QString& var = names[n];
                if (var.isEmpty() || var == o["var"].toString()) continue;
                for (const auto w : items)
                {
                    const auto c = w.toObject();
                    if (c["var"].toString() != var || c["kind"].toString() == "import") continue;
                    for (int l : linesOf(c)) if (!out.contains(l)) { out << l; if (madeOf && (n < inputs || below)) *madeOf << l; grew = true; }
                }
            }
        }
        if (!grew) break;
    }
    return out;
}

void ScenePanel::lightSelected()
{
    QList<int> madeOf;
    const QList<int> lit = withParts(selectedLines(), &madeOf);
    emit(highlightLines(lit, madeOf));
    if (std::getenv("FIELDES_TIMING"))
        for (const auto& m : selectedModels())
            fprintf(stderr, "[select] selected model %s: var %d, visible %d, failed %d, type %s, line %d\n", m.item["var"].toString().toUtf8().constData(), int(m.item.contains("var")),
                    int(m.item["visible"].toBool()), int(m.item["failed"].toBool()), m.item["type"].toString().toUtf8().constData(), m.item["line"].toInt());
}

QList<int> ScenePanel::selectedLines() const
{
    QList<int> out;
    for (auto row : m_tree->selectedItems())
    {
        for (int l : rowLines(row)) if (!out.contains(l)) out << l;
    }
    return out;
}

QJsonObject ScenePanel::modelOfRow(QTreeWidgetItem* row) const
{
    // The model a row stands for: a variable, or an expression displayed on its own (nothing for the other rows)
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    const auto it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    QJsonObject model;
    if (type == "item") model = it;
    else if (type == "part")
    {
        const int k = row->data(COL_NAME, ROLE_PART).toInt();
        const auto p = it["parts"].toArray()[k].toObject();
        if (p.contains("var")) model = itemForVar(p["var"].toString());
        else if (it.contains("index") && it["index"].toInt() == k) model = it;
    }
    if (model.isEmpty() || model["failed"].toBool() || model["kind"].toString() == "failed") return QJsonObject();
    return (model.contains("var") || model["kind"].toString() == "display") ? model : QJsonObject();
}

bool ScenePanel::lockedInMulti() const
{
    // A selection of several models that has a locked one in it: it can be selected and operated on, but not moved or edited
    const auto models = selectedModels();
    if (models.size() < 2) return false;
    for (const Model& m : models)
    {
        if (m.item.contains("locked")) return true;
    }
    return false;
}

void ScenePanel::noteLockedInMulti(bool warn)
{
    const bool now = lockedInMulti();
    if (now && !m_lockedInMulti && warn) QTimer::singleShot(0, this, [this]{ warnLockedMultiSelect(); });
    m_lockedInMulti = now;
    updateMultiNote();
}

void ScenePanel::warnLockedMultiSelect()
{
    QSettings store;
    if (store.value("hidden-messages/locked-in-multi-select", false).toBool()) return;
    const QString text = T("When a locked object is part of a multi select, the multi selection can no longer be moved or edited.");
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
    {
        fprintf(stderr, "[warning] %s\n", text.toUtf8().constData());
        return;
    }
    QMessageBox box(QMessageBox::Warning, T("Locked shapes"), text, QMessageBox::Ok, this);
    box.setInformativeText(T("It can still be unlocked (R, or a lock button) and combined, hidden or deleted. Unlock the locked "
                           "ones and the selection can be moved again."));
    auto again = new QCheckBox(T("Do not show this message again"));
    box.setCheckBox(again);
    box.exec();
    if (again->isChecked()) store.setValue("hidden-messages/locked-in-multi-select", true);
}

void ScenePanel::updateMultiNote()
{
    // The multi-select state is not an edit mode of any model: the line under the tree says what it is.  So does a locked
    // model that is selected on its own: nothing appears to drag, and the reason is that it is locked
    const auto models = selectedModels();
    const int n = models.size();
    int movable = 0;                            // (a condition has no gizmo: it is not moved with the others)
    for (const Model& m : models) movable += m.item["no_gizmo"].toBool() ? 0 : 1;
    QString mine;
    if (n >= 2 && lockedInMulti())
    {
        int locked = 0;
        for (const Model& m : models) locked += m.item.contains("locked") ? 1 : 0;
        mine = T("%1 models selected, %2 locked: a selection with a locked model cannot be moved or edited. Unlock "
                       "them (R) and one gizmo moves them all.").arg(n).arg(locked);
    }
    else if (movable >= 2)
    {
        mine = T("%1 models selected: one gizmo moves them all. Each keeps its own gizmo mode (E) for "
                       "when it is selected alone.").arg(movable);
    }
    else if (n == 1 && models[0].item.contains("locked") && models[0].item.contains("var"))
    {
        mine = T("%1 is locked, so it has no gizmo and its surfaces cannot be dragged. Unlock it with its lock button (or R).")
                   .arg(models[0].item["var"].toString());
    }
    else if (n == 1 && !noDragReason(models[0].item, false).isEmpty())
    {
        // (the model that is selected and cannot be pulled by its surfaces says why, as its orange dot does)
        mine = models[0].item["var"].toString() + ": " + noDragReason(models[0].item, false);
    }
    if (!mine.isEmpty())
    {
        if (m_note->text().isEmpty() || m_multiNote)
        {
            m_multiNote = true;
            m_note->setText(mine);
            setCollapsed(m_collapsed);
        }
    }
    else if (m_multiNote)
    {
        m_multiNote = false;
        m_note->setText(QString());
        setCollapsed(m_collapsed);
    }
}

void ScenePanel::prepareNow()
{
    m_prepareTimer.stop();
    prepareSelection();
}

void ScenePanel::updateFieldView()
{
    // The selected models that are fields: the field viewer shows them (a field has no body to draw: it has a value at every point,
    // and the viewer colours a disc by that value); with several, a menu in it chooses the one shown
    // (selecting a field opens its viewer; letting it go does not close it -- only a click on its icon does: the view keeps what is open, see View::openFieldsAlso)
    QStringList keys;
    for (const auto& m : selectedModels())
    {
        const QJsonObject& t = m.item;
        if (t["type"].toString() == "field" && !t["failed"].toBool())
            keys << (t.contains("var") ? t["var"].toString() : "line:" + QString::number(t["line"].toInt()));
    }
    const QString joined = keys.join('|');
    if (joined == m_fieldKeyShown) return;
    m_fieldKeyShown = joined;
    emit(fieldsSelected(keys));
}

void ScenePanel::updateProvisional()
{
    // One selected model that is shown, can have a gizmo, and has no numbers for it yet: the view draws its gizmo at once, from
    // where the model is (the middle of its box, which is where the real one will be)
    const auto models = selectedModels();
    if (models.size() == 1)
    {
        const QJsonObject t = models[0].item;
        const bool numbers = placementHasNumbers(t);
        const auto b = t["bounds"].toArray();
        if (!numbers && b.size() == 2 && t["visible"].toBool() && !t["failed"].toBool() && !t["reassigned"].toBool() &&
            !t["no_gizmo"].toBool() && !t.contains("locked") && t["mode"].toString("click") != "never" && !linesOf(t).isEmpty())
        {
            const auto lo = b[0].toArray(), hi = b[1].toArray();
            const QVector3D pivot(float(lo[0].toDouble() + hi[0].toDouble()) / 2, float(lo[1].toDouble() + hi[1].toDouble()) / 2,
                                  float(lo[2].toDouble() + hi[2].toDouble()) / 2);
            emit(provisionalGizmo(true, pivot, linesOf(t)));
            return;
        }
    }
    emit(provisionalGizmo(false, QVector3D(), QList<int>()));
}

QList<QJsonObject> ScenePanel::extrusionsToPrepare() const
{
    QList<QJsonObject> out;
    for (const auto v : m_scene["items"].toArray())
    {
        const QJsonObject e = v.toObject();
        if (e["callee"].toString() != "extrude" || !e.contains("var") || e["failed"].toBool() || e["reassigned"].toBool() || e.contains("handles") || e.contains("locked") || !e["visible"].toBool(true)) continue;
        if (!e["can_handles"].toBool() || e["handle_count"].toInt() > kAutoHandleNumbers || m_handlesTried.contains(keyOf(e))) continue;
        out << e;
    }
    return out;
}

void ScenePanel::prepareSelection()
{
    // The selected models are made ready to be dragged.  Pulling a shape's surfaces is always there, so a model that has
    // no numbers to pull them by gets them -- a `handles(x, [...])` line -- when they are no more than kAutoHandleNumbers (a bigger one
    // has an orange dot in the tree and is moved by its gizmo).  The gizmo is shown by its mode (click: while the model is selected) and
    // moves what has numbers to move it
    // by -- the `position=`, `rotation=` and `scale=` arguments of its call, which a model that has none gets too (written when
    // it has no line).  Nothing else about the model changes
    auto models = selectedModels();
    // (and the points the open fields are made of: their gizmos are shown, so they are made ready to be dragged as if they were selected -- see gizmoModeOfLine)
    for (const Model& fp : fieldPointModels())
    {
        bool listed = false;
        for (const Model& m : models) listed = listed || keyOf(m.item) == keyOf(fp.item);
        if (!listed) models << fp;
    }
    // (a selection of several with a locked model in it is not moved or edited: nothing is written for it)
    const QList<QJsonObject> extrusions = extrusionsToPrepare();
    if ((models.isEmpty() && extrusions.isEmpty()) || lockedInMulti())
    {
        // (nothing to prepare: what was waiting for the scene goes ahead)
        if (m_afterRun)
        {
            const auto later = m_afterRun;
            m_afterRun = nullptr;
            QTimer::singleShot(0, this, later);
        }
        return;
    }
    if (m_editPending && m_editClock.elapsed() < 20000)
    {
        m_prepareAgain = true;                  // (the scene is out of date until the run of the last edit is done)
        return;
    }
    // The tree is a prediction: an edit of its buttons has been followed, and the run that answers it is not done.  What is written now
    // would make the rows wrong again (the lines it adds are not in them) and the next click would wait for the run; it is written
    // when the scene is there, as it is for every run (setScene starts this again)
    if (m_predicted)
    {
        m_prepareAgain = true;
        return;
    }
    if (!m_scene["run_done"].toBool() && !m_scene["errored"].toBool())
    {
        m_prepareAgain = true;
        return;
    }
    QList<TextEdit> edits;
    QStringList names;
    QStringList reselect;           // (what is selected after the run: an expression that is named is another model)
    bool naming = false;
    ModeImports imports;

    // Whether a model is made ready: it is shown (a model that is not shown has nothing to drag, and its numbers stay as they
    // are for the models made of it), and it has no gizmo line with numbers or no way of pulling its surfaces yet
    const QString allText = m_source ? m_source() : QString();
    QSet<QString> partKeys;
    auto ownPlacement = [&](const QJsonObject& q) {
        const QString c = q["callee"].toString();
        return c == "place" || c == "handles" || c == "lock" || c == "instance";           // (these are the placement of what they are given: their numbers are theirs)
    };
    std::function<void(const QJsonObject&, QList<QJsonObject>&, QSet<QString>&, int)> collectParts =
        [&](const QJsonObject& op, QList<QJsonObject>& out, QSet<QString>& seenKeys, int depth) {
            if (depth > 16) return;
            for (const QString& input : directInputs(op))
            {
                const QJsonObject q = itemForVar(input);
                if (q.isEmpty() || seenKeys.contains(keyOf(q))) continue;
                seenKeys.insert(keyOf(q));
                const QString type = q["type"].toString();
                if (type == "point" || type == "field" || type == "symmetry" || type == "conditions" || type == "material" || q["callee"].toString() == "point") continue;
                if (q["role"].toString() == "operation" && !ownPlacement(q))
                {
                    collectParts(q, out, seenKeys, depth + 1);
                    continue;
                }
                if (!q.contains("var") || q["kind"].toString() == "display" || q["failed"].toBool() || q["reassigned"].toBool() || q["no_gizmo"].toBool() || q.contains("locked")) continue;
                out << q;
            }
        };
    auto partsOf = [&](const QJsonObject& op) {
        QList<QJsonObject> out;
        QSet<QString> seenKeys;
        if (op["role"].toString() == "operation" && !ownPlacement(op) && !op["from_import"].toBool() && !isSimulation(op["callee"].toString()) && !symmetryImageModel(op) && !linkedModel(op))
            collectParts(op, out, seenKeys, 0);
        return out;
    };
    bool waitsForRun = false;
    auto unmeasured = [&](const QJsonObject& t) {
        return !m_scene["run_done"].toBool() && !m_scene["errored"].toBool() && !t.contains("can_handles") && !t.contains("handles");
    };
    auto prepares = [&](const QJsonObject& t, bool* gizmoOut, bool* handlesOut) {
        // (a point found on a body is given its influence, and nothing else -- see foundPointTakesInfluence)
        if (foundPointTakesInfluence(t) && pointLacksInfluence(t) && t.contains("var") && !t["failed"].toBool() && !t["reassigned"].toBool() && !t.contains("locked") && t["visible"].toBool())
        {
            *gizmoOut = true;
            *handlesOut = false;
            return true;
        }
        if (t["kind"].toString() == "display" || t["failed"].toBool() || t["reassigned"].toBool() ||
            t["no_gizmo"].toBool() || !t.contains("var") || t.contains("locked") || (!t["visible"].toBool() && !partKeys.contains(keyOf(t))) ||
            t["type"].toString() == "field")                // (a field is not drawn: it has nothing to drag)
            return false;
        const QString var = t["var"].toString();
        bool needGizmo = !placementHasNumbers(t) || pointLacksInfluence(t);
        // (the scene may be a run behind the text: a placement that is there already is never written twice)
        const QJsonObject pl = t["placement"].toObject();
        if (needGizmo && pl["form"].toString("none") == "none")
        {
            if (QRegularExpression(QString("^\\s*%1\\s*=\\s*place\\(\\s*%1\\b").arg(QRegularExpression::escape(var)),
                                   QRegularExpression::MultilineOption).match(allText).hasMatch())
                needGizmo = false;
            else if (pl["placeable"].toBool())
            {
                QStringList defined;
                for (int L = t["line"].toInt() - 1; L <= t["end_line"].toInt() - 1; ++L) defined << lineText(L);
                static const QRegularExpression written(R"(\b(?:position|rotation)\s*=\s*\()");
                if (written.match(defined.join('\n')).hasMatch()) needGizmo = false;
            }
        }
        // (a model made of a 2D shape that has its handles and its gizmo has the shape's numbers for its sides, and its two ends -- `ends_only` -- are numbers of its own: it is given those)
        bool needHandles = (!t["has_var"].toBool() || t["ends_only"].toBool()) && !t.contains("handles") && t["can_handles"].toBool() &&
                          t["handle_count"].toInt() <= kAutoHandleNumbers && !m_handlesTried.contains(keyOf(t));
        if (needHandles &&
            QRegularExpression(QString("^\\s*%1\\s*=\\s*handles\\(\\s*%1\\b").arg(QRegularExpression::escape(var)),
                               QRegularExpression::MultilineOption).match(allText).hasMatch())
            needHandles = false;
        if (needGizmo && t["type"].toString() != QLatin1String("point") && pl["frame"].toString() != QLatin1String("origin") && pl["place"].toArray().size() != 3)
            needGizmo = false;
        if (!partsOf(t).isEmpty()) needGizmo = false;
        if ((needGizmo || needHandles) && unmeasured(t))
        {
            waitsForRun = true;
            *gizmoOut = false;
            *handlesOut = false;
            if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
                fprintf(stderr, "[prepare] %s: waits for the run (the scene is not of a finished run and has no handle count for it)\n", var.toUtf8().constData());
            return false;
        }
        *gizmoOut = needGizmo;
        *handlesOut = needHandles;
        if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION") && (needGizmo || needHandles))
            fprintf(stderr, "[prepare] %s: gizmo %d handles %d (can_handles %d, handle_count %d, has_var %d, run_done %d)\n", var.toUtf8().constData(), needGizmo ? 1 : 0, needHandles ? 1 : 0,
                    t["can_handles"].toBool() ? 1 : 0, t["handle_count"].toInt(), t["has_var"].toBool() ? 1 : 0, m_scene["run_done"].toBool() ? 1 : 0);
        return needGizmo || needHandles;
    };
    // A model made of another has that one's numbers among its own: when the other gets numbers of its own (a handles() and a
    // placement), a handles() line of the model made of it no longer fits its numbers.  That line goes -- what it is made of
    // has the numbers to pull its surfaces by -- and a model made of it is not given one
    QSet<QString> madeOfPrepared, dropped;
    auto markMadeOf = [&](const QJsonObject& prepared) {
        for (const auto v : m_scene["items"].toArray())
        {
            const auto d = v.toObject();
            if (d.contains("var") && d["var"].toString() != prepared["var"].toString() && dependsOn(d, prepared))
                madeOfPrepared.insert(keyOf(d));
        }
    };
    for (const Model& m : models)
    {
        bool g = false, e = false;
        if (prepares(m.item, &g, &e)) markMadeOf(m.item);
        for (const QJsonObject& part : partsOf(m.item))
        {
            partKeys.insert(keyOf(part));
            bool pg = false, pe = false;
            if (prepares(part, &pg, &pe)) markMadeOf(part);
        }
    }
    for (const auto v : m_scene["items"].toArray())
    {
        const auto d = v.toObject();
        if (!madeOfPrepared.contains(keyOf(d)) || !d.contains("handles") || dropped.contains(keyOf(d))) continue;
        const auto ex = d["handles"].toObject();
        edits << deleteLines(ex["line"].toInt() - 1, ex["end_line"].toInt() - 1);
        dropped.insert(keyOf(d));
        m_handlesTried.remove(keyOf(d));        // (the model is given the numbers that are its own -- its ends -- when it is selected next)
        names << d["var"].toString();
    }

    // A linked copy (`copy = instance(model)`) is pulled by the numbers of its original: the original is made ready to be pulled too -- handles, nothing else -- so that the
    // surfaces of either can be dragged, and dragging one moves both
    QList<QPair<QJsonObject, bool>> todo;               // (the model, and whether only its handles are written: the original of a linked copy)
    for (const Model& m : models)
    {
        if (!symmetryImageModel(m.item))
        {
            todo << qMakePair(m.item, false);
            for (const QJsonObject& part : partsOf(m.item))
            {
                bool listed = false;
                for (const auto& e : todo) listed = listed || keyOf(e.first) == keyOf(part);
                if (listed || symmetryImageModel(part)) continue;
                todo << qMakePair(part, false);
                partKeys.insert(keyOf(part));
            }
            const QString outline = m.item["callee"].toString();
            if ((outline == "profile" || outline == "polyline" || outline == "spline" || outline == "morph_polyhedron" || outline == "morph_body") && m.item["mode"].toString("click") != "never")
            {
                for (const QString& input : directInputs(m.item))
                {
                    const QJsonObject p = itemForVar(input);
                    if (p.isEmpty() || symmetryImageModel(p) || (p["type"].toString() != "point" && p["callee"].toString() != "point")) continue;
                    bool listed = false;
                    for (const auto& e : todo) listed = listed || keyOf(e.first) == keyOf(p);
                    if (!listed) todo << qMakePair(p, false);
                }
            }
            continue;
        }
        // The image of a model has no numbers of its own: its gizmo is the original's, so the original is what is made ready (and dragging the image drags it)
        for (const QString& input : directInputs(m.item))
        {
            const QJsonObject original = itemForVar(input);
            if (original.isEmpty() || symmetryModel(original)) continue;       // (the symmetry the image is made in has its gizmo already, and it is not what is pulled)
            bool listed = false;
            for (const auto& e : todo) listed = listed || keyOf(e.first) == keyOf(original);
            if (!listed) todo << qMakePair(original, false);
        }
    }
    for (const Model& m : models)
    {
        if (!linkedModel(m.item)) continue;
        for (const QString& input : directInputs(m.item))
        {
            const QJsonObject original = itemForVar(input);
            if (original.isEmpty()) continue;
            bool listed = false;
            for (const auto& e : todo) listed = listed || keyOf(e.first) == keyOf(original);
            if (!listed) todo << qMakePair(original, true);
        }
    }
    // (the extrusions that are shown and have no numbers yet: their handles, nothing else)
    for (const QJsonObject& e : extrusions)
    {
        bool listed = false;
        for (const auto& entry : todo) listed = listed || keyOf(entry.first) == keyOf(e);
        if (!listed) todo << qMakePair(e, true);
    }
    for (const auto& entry : todo)
    {
        const QJsonObject& t = entry.first;
        const bool handlesOnly = entry.second;
        if (!handlesOnly && t["kind"].toString() == "display" && !t["failed"].toBool())
        {
            // An expression displayed on its own (`sphere(3)`) has no name, so nothing to hang a gizmo line under:
            // it is given one first, as the gizmo button does, and gets its lines after the run
            const QString name = t["new_var"].toString();
            const auto span = t["span"].toArray();            // [line, column, end line, end column]
            bool named = false;
            if (t["can_name"].toBool() && t["visible"].toBool() && !name.isEmpty() && span.size() == 4)
            {
                const int a = span[0].toInt() - 1, b = span[2].toInt() - 1;
                if (beginAlike(lineText(a).mid(span[1].toInt()), t["label"].toString().section("...", 0, 0)))
                {
                    const QString last = lineText(b);
                    edits << TextEdit{a, span[1].toInt(), a, span[1].toInt(), name + " = "};
                    edits << TextEdit{b, int(last.size()), b, int(last.size()), "\n" + name};
                    reselect << "shape:" + name;
                    names << name;
                    naming = named = true;
                }
            }
            if (!named) reselect << keyOf(t);
            continue;
        }
        if (!handlesOnly && !partKeys.contains(keyOf(t))) reselect << keyOf(t);
        bool needGizmo = false, needHandles = false;
        if (!prepares(t, &needGizmo, &needHandles)) continue;
        if (handlesOnly) needGizmo = false;
        if (madeOfPrepared.contains(keyOf(t))) needHandles = false;
        if (!needGizmo && !needHandles) continue;
        const QString var = t["var"].toString();
        const bool hasHandles = t.contains("handles") && !dropped.contains(keyOf(t));
        const QString indent = indentOf(lineText(t["line"].toInt() - 1));
        const int b = t["end_line"].toInt() - 1;
        QString block;
        if (needHandles)
        {
            m_handlesTried << keyOf(t);                  // (once: a shape that cannot be exposed is not asked again)
            bool later = false;
            block = handlesBlock(t, nullptr, &later);
            if (later)
            {
                // (the run that has this model has not finished: not "cannot be exposed" -- it is asked again when the scene of that run arrives)
                m_handlesTried.remove(keyOf(t));
                m_prepareAgain = true;
            }
            if (!block.isEmpty()) imports.handles = true;
        }
        if (!needGizmo && block.isEmpty()) continue;
        // The handles go under the definition (and under the ones it has).  The placement is in the definition's call -- or, for a model that is not made by a call that takes it, a
        // statement under the handles
        const QJsonObject placement = t["placement"].toObject();
        const bool statement = !placement["placeable"].toBool() && placement["form"].toString("none") != "call";
        QString handlesText;
        if (!block.isEmpty()) handlesText = "\n" + block;
        if (needGizmo)
        {
            const bool together = statement && !hasHandles;             // (the handles and the statement are one edit: they stand in that order)
            const QList<QPair<QString, QString>> wanted = foundPointTakesInfluence(t) ? QList<QPair<QString, QString>>{qMakePair(QString("influence"), QString("var(1)"))}
                                                                                      : gizmoArguments(!copyHasNoScale(t) && !symmetryModel(t), pointTakesInfluence(t), !pointTakesInfluence(t) || pointIsUsed(m_scene["items"].toArray(), t), positionDefault(atDrawnMiddle(t)));
            if (!placementEdits(t, wanted, QStringList(), edits, imports, together ? handlesText : QString()))
            {
                refuseOutOfDate();
                return;
            }
            if (together) handlesText.clear();
        }
        if (!handlesText.isEmpty())
        {
            const int after = hasHandles ? t["handles"].toObject()["end_line"].toInt() - 1 : b;
            const QString last = lineText(after);
            edits << TextEdit{after, int(last.size()), after, int(last.size()), handlesText};
        }
        names << var;
    }
    if (waitsForRun) m_prepareAgain = true;         // (asked for again when the scene of the run is there: setScene)
    if (edits.isEmpty())
    {
        // (the scene is not of a finished run: what waits for the scene waits for that one, and this is done again when it is there)
        if (waitsForRun) return;
        // (nothing to prepare: a menu entry that was waiting for the scene goes ahead)
        if (m_afterRun)
        {
            const auto later = m_afterRun;
            m_afterRun = nullptr;
            QTimer::singleShot(0, this, later);
        }
        return;
    }
    if (imports.gizmo) addImportIfMissing(edits, "place", "placement");
    if (imports.handles) addImportIfMissing(edits, "handles", "handles");
    m_editPending = true;
    m_editClock.start();
    if (naming)
    {
        // (the selection is the same models once the script has run, the named ones under their new names; they
        // get their lines then)
        m_reselect = reselect;
        m_reselectTries = 0;
        m_prepareAgain = true;
    }
    emit(editScript(edits, "Make " + names.join(", ") + " draggable"));
}

void ScenePanel::onSelectionChanged()
{
    if (m_rebuilding) return;
    noteLockedInMulti(true);
    // The order the rows were selected in (the first one is what a subtraction subtracts from): the ones that went
    // are dropped, the ones that came are put at the end -- in tree order when several came at once
    QSet<QString> now;
    for (auto row : m_tree->selectedItems()) now << row->data(COL_NAME, ROLE_KEY).toString();
    for (int i = m_selectOrder.size() - 1; i >= 0; --i)
    {
        if (!now.contains(m_selectOrder[i])) m_selectOrder.removeAt(i);
    }
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        const QString key = (*i)->data(COL_NAME, ROLE_KEY).toString();
        if (now.contains(key) && !m_selectOrder.contains(key)) m_selectOrder << key;
    }
    lightSelected();
    updateActiveSymmetry();
    updateMultiNote();
    updateProvisional();
    updateFieldView();
    // (once the selection has settled: a rectangle selects its models one after the other)
    if (!selectedModels().isEmpty() && !m_treeHeld) m_prepareTimer.start();
}

QList<ScenePanel::Model> ScenePanel::selectedModels() const
{
    QHash<QString, QTreeWidgetItem*> rows;
    for (auto row : m_tree->selectedItems()) rows[row->data(COL_NAME, ROLE_KEY).toString()] = row;
    QList<Model> out;
    QSet<QString> seen;
    QStringList order = m_selectOrder;
    for (auto it = rows.constBegin(); it != rows.constEnd(); ++it)
    {
        if (!order.contains(it.key())) order << it.key();       // (defensive: a row the order does not know)
    }
    for (const QString& key : order)
    {
        auto row = rows.value(key);
        if (!row) continue;
        const QJsonObject item = modelOfRow(row);
        if (item.isEmpty()) continue;
        const QString k = keyOf(item);
        if (seen.contains(k)) continue;
        Model m;
        if (!describeModel(item, &m.source, &m.after)) continue;
        m.item = item;
        seen << k;
        out << m;
    }
    return out;
}

QList<ScenePanel::Model> ScenePanel::operandsFor(int line0, bool fallback) const
{
    const QList<Model> picked = selectedModels();
    if (line0 < 0)
    {
        // (empty space: the selected models, else the last one the script defines)
        if (!picked.isEmpty() || !fallback) return picked;
        Model m;
        m.item = defaultModel();
        if (describeModel(m.item, &m.source, &m.after)) return {m};
        return {};
    }
    Model clicked;
    if (!resolveModel(line0, &clicked.item, &clicked.source, &clicked.after)) return {};
    // (a shape that is one of several selected ones stands for all of them; another one stands for itself)
    if (picked.size() >= 2)
    {
        for (const Model& p : picked)
        {
            if (keyOf(p.item) == keyOf(clicked.item)) return picked;
        }
    }
    return {clicked};
}

bool ScenePanel::combines(const QString& operation) const
{
    if (m_combining.isEmpty() && m_support)
    {
        // (which operations of the menu take several models: the interpreter's list says)
        QString error;
        const auto doc = QJsonDocument::fromJson(m_support("menu_catalog", modellingSuite(), &error).toUtf8());
        for (const auto v : doc.object()["operations"].toArray())
        {
            const auto o = v.toObject();
            if (o["group"].toString() == "Simulations") m_simulations.insert(o["name"].toString());
            m_combining[o["name"].toString()] = o["other"].toBool();
            m_needsSecond[o["name"].toString()] = o["needs_other"].toBool(o["other"].toBool());
        }
        for (const auto v : doc.object()["primitives"].toArray())
        {
            const auto p = v.toObject();
            if (p["with_bodies"].toBool()) m_withBodies.insert(p["name"].toString());
            if (p["from_selection"].toBool()) m_fromSelection.insert(p["name"].toString());
        }
    }
    return m_combining.value(operation, false);
}

bool ScenePanel::pointsOnly(int line0) const
{
    const QList<Model> operands = operandsFor(line0, false);
    if (operands.isEmpty()) return false;
    for (const Model& m : operands)
    {
        if (m.item["type"].toString() != "point") return false;
    }
    return true;
}

bool ScenePanel::isSimulation(const QString& operation) const
{
    combines(operation);            // (reads the interpreter's list the first time)
    return m_simulations.contains(operation);
}

bool ScenePanel::takesBodies(const QString& primitive) const
{
    combines(primitive);            // (reads the interpreter's list the first time)
    return m_withBodies.contains(primitive);
}

bool ScenePanel::fromSelection(const QString& primitive) const
{
    combines(primitive);            // (reads the interpreter's list the first time)
    return m_fromSelection.contains(primitive);
}

bool ScenePanel::needsSecond(const QString& operation) const
{
    combines(operation);            // (reads the interpreter's list the first time)
    return m_needsSecond.value(operation, false);
}

////////////////////////////////////////////////////////////////////////////////
// The viewport's menus and the I key

bool ScenePanel::selectVar(const QString& var, bool add)
{
    const auto it = itemForVar(var);
    if (it.isEmpty()) return false;
    const QString key = keyOf(it);
    const QItemSelectionModel::SelectionFlags how =
        (add ? QItemSelectionModel::Select : QItemSelectionModel::ClearAndSelect) | QItemSelectionModel::Rows;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        if ((*i)->data(COL_NAME, ROLE_KEY).toString() == key &&
            (*i)->data(COL_NAME, ROLE_TYPE).toString() == "item")
        {
            expandTo(*i);
            m_tree->setCurrentItem(*i, 0, how);
            m_tree->scrollToItem(*i);
            select(*i, false);
            return true;
        }
    }
    // (a part of an import that is a model of the script is a row under its file: that row stands for it)
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        if ((*i)->data(COL_NAME, ROLE_TYPE).toString() != "part") continue;
        const auto imp = (*i)->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const auto parts = imp["parts"].toArray();
        const int k = (*i)->data(COL_NAME, ROLE_PART).toInt();
        if (k >= 0 && k < parts.size() && parts[k].toObject()["var"].toString() == var)
        {
            expandTo(*i);
            m_tree->setCurrentItem(*i, 0, how);
            m_tree->scrollToItem(*i);
            select(*i, false);
            return true;
        }
    }
    return false;
}

QString ScenePanel::freeName(const QString& base) const
{
    // (never the library's own name: `sphere = sphere(...)` would shadow the function)
    const QString src = m_source ? m_source() : QString();
    for (int n = 1;; ++n)
    {
        const QString name = base + "_" + QString::number(n);
        if (!QRegularExpression("\\b" + QRegularExpression::escape(name) + "\\b").match(src).hasMatch()) return name;
    }
}

QJsonObject ScenePanel::defaultModel() const
{
    // The selected model, else the last one the script defines
    if (m_tree->currentItem())
    {
        const QJsonObject t = selectedTarget();
        if (!t.isEmpty()) return t;
    }
    QJsonObject last;
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["failed"].toBool() || o["reassigned"].toBool() || o["kind"].toString() == "failed") continue;
        if (o.contains("var")) last = o;
    }
    return last;
}

bool ScenePanel::hasModel() const
{
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["failed"].toBool() || o["kind"].toString() == "failed") continue;
        if (o.contains("var") || o["kind"].toString() == "display") return true;
    }
    return false;
}

bool ScenePanel::entryAllowed(const QString& kind, const QString& name, int line0) const
{
    if (fitsOperands(kind, name, line0)) return true;
    // Nothing is selected, in the menu of empty space: the last model of the script is what an operation would work on, and when that is not what it takes nothing is left out for
    // it -- the operation is written with a placeholder (`...`) where the model goes (createFromMenu does the same)
    return kind == "operation" && line0 < 0 && selectedModels().isEmpty();
}

bool ScenePanel::fitsOperands(const QString& kind, const QString& name, int line0) const
{
    if (!m_support) return true;
    // The request of createFromMenu for this entry and this selection (what the library writes it from), without writing anything
    const bool operation = kind == "operation";
    // A new model in the menu of a MODEL (line0 >= 0): whether it fits the model(s) the menu is about is for the library to say, for every entry and not only the ones that take
    // models (menu_catalog._primitive_fits: a thing made by number is a placement, always valid; a line is made of points, a material is something a simulation takes ...)
    const bool onModel = kind == "primitive" && line0 >= 0;
    // (only what IS selected, or the model the menu is on: the last model of the script is what an OPERATION works on when nothing is selected, a new shape is not made of it -- a profile
    // made on empty space with a lone spline in the script was `profile(spline)`)
    const QList<Model> picked = (kind == "primitive" && (takesBodies(name) || onModel)) ? operandsFor(line0, false) : QList<Model>();
    const auto regionKind = [](const QJsonObject& it) {
        const QString type = it["type"].toString();
        return type == "surface" || type == "field";
    };
    const bool regionOnly = picked.size() == 1 && regionKind(picked[0].item) && (line0 >= 0 || !selectedModels().isEmpty());
    const bool withBodies = picked.size() >= 2 || regionOnly || (kind == "primitive" && !picked.isEmpty() && (fromSelection(name) || onModel));
    if (!operation && !withBodies) return true;             // (no model is needed for it, or none is selected)
    const QList<Model> operands = operandsFor(line0, !(operation && isSimulation(name)));
    if (operands.isEmpty()) return true;                    // (no model to work on: the menu says so itself -- a simulation writes placeholders)
    const bool combining = withBodies || combines(name);
    QJsonObject bodyItem = operands[0].item;
    QString body = operands[0].source, other;
    QJsonArray othersInfo;
    if (regionOnly)
    {
        QJsonObject info;
        info["name"] = operands[0].source;
        info["type"] = operands[0].item["type"].toString();
        info["role"] = QString();
        info["cls"] = operands[0].item["cls"].toString();
        info["symmetry_image"] = operands[0].item["symmetry_image"].toBool();       // (what is the images of a model has no images of its own made)
        othersInfo.append(info);
        other = operands[0].source;
        body.clear();
        bodyItem = QJsonObject();
    }
    if (combining && operands.size() >= 2)
    {
        QStringList names;
        for (int i = 1; i < operands.size(); ++i)
        {
            names << operands[i].source;
            QJsonObject info;
            info["name"] = operands[i].source;
            info["type"] = operands[i].item["type"].toString();
            info["role"] = operands[i].item["condition_role"].toString();
            info["cls"] = operands[i].item["cls"].toString();
            info["symmetry_image"] = operands[i].item["symmetry_image"].toBool();       // (what is the images of a model has no images of its own made)
            othersInfo.append(info);
        }
        other = names.join(", ");
    }
    else if (combining && needsSecond(name))
    {
        // One model is selected and the entry needs a second: it takes the last other model of the script (what createFromMenu writes), so that pair is what is checked --
        // an entry is valid when the pair is what it takes, not whenever there is some other model.  (No other model at all: the menu says that itself)
        QJsonObject second;
        for (const auto v : m_scene["items"].toArray())
        {
            const auto o = v.toObject();
            if (o["failed"].toBool() || o["reassigned"].toBool() || o["kind"].toString() == "failed") continue;
            if (o.contains("var") && o["var"].toString() != operands[0].item["var"].toString()) second = o;
        }
        if (second.isEmpty()) return true;
        QJsonObject info;
        info["name"] = second["var"].toString();
        info["type"] = second["type"].toString();
        info["role"] = second["condition_role"].toString();
        info["cls"] = second["cls"].toString();
        info["symmetry_image"] = second["symmetry_image"].toBool();       // (what is the images of a model has no images of its own made)
        othersInfo.append(info);
        other = second["var"].toString();
    }
    QJsonObject request;
    request["kind"] = kind;
    request["name"] = name;
    request["x"] = 0;
    request["y"] = 0;
    request["z"] = 0;
    request["scale"] = 1;
    request["body"] = body;
    request["other"] = other;
    if (!othersInfo.isEmpty()) request["others"] = othersInfo;
    if (!bodyItem.isEmpty())
    {
        QJsonObject info;
        info["type"] = bodyItem["type"].toString();
        info["role"] = bodyItem["condition_role"].toString();
        info["cls"] = bodyItem["cls"].toString();
        info["symmetry_image"] = bodyItem["symmetry_image"].toBool();       // (what is the images of a model has no images of its own made)
        info["part"] = bodyItem["part_name"].toString();
        if (bodyItem.contains("path")) info["path"] = bodyItem["path"].toString();        // (an import: its file)
        request["body_info"] = info;
    }
    request["var"] = "x";
    if (onModel) request["check"] = true;                     // (the library refuses what does not fit, instead of falling back to the entry's own template)
    if (bodyItem["bounds"].toArray().size() == 2)
    {
        request["lo"] = bodyItem["bounds"].toArray()[0];
        request["hi"] = bodyItem["bounds"].toArray()[1];
    }
    QString error;
    const QString call = m_support("menu_call", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    return !call.isEmpty();
}

bool ScenePanel::shownAtLine(int line1) const
{
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["line"].toInt() == line1 && o.contains("var") && o["kind"].toString() != "import") return o["visible"].toBool();
    }
    return true;
}

bool ScenePanel::hasOtherModel(int line0) const
{
    // (several models selected: the operations that combine models work on them)
    if (operandsFor(line0).size() >= 2) return true;
    QJsonObject target;
    QString source;
    int after = 0;
    if (line0 >= 0) resolveModel(line0, &target, &source, &after);
    else target = defaultModel();
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["failed"].toBool() || o["reassigned"].toBool() || o["kind"].toString() == "failed") continue;
        if (o.contains("var") && o["var"].toString() != target["var"].toString()) return true;
    }
    return false;
}

// Whether a statement can be written under this (0-based) line of the script without cutting anything in two: the line is not
// indented, does not open a block or end in a continuation, and leaves no bracket open
static bool canInsertAfter(const QStringList& lines, int line0)
{
    const QString own = lines[line0];
    if (!own.isEmpty() && own[0].isSpace()) return false;
    const QString trimmed = own.trimmed();
    if (trimmed.endsWith(':') || trimmed.endsWith('\\') || trimmed.endsWith(',')) return false;
    int depth = 0;
    QChar quote;
    for (int i = 0; i <= line0; ++i)
    {
        const QString& s = lines[i];
        for (int k = 0; k < s.size(); ++k)
        {
            const QChar c = s[k];
            if (!quote.isNull())
            {
                if (c == '\\') ++k;
                else if (c == quote) quote = QChar();
                continue;
            }
            if (c == '#') break;
            if (c == '"' || c == '\'') quote = c;
            else if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}') --depth;
        }
        quote = QChar();                    // (a string that does not end on its line is not looked into)
    }
    return depth <= 0;
}

// Whether a statement can START on this (0-based) line without cutting anything in two: the line is not inside a block (it is not indented, and the first line with something on it
// from here on is not either), the line above does not open a block or continue (`:`, `\`, `,`), and no bracket is open above it.  (What canInsertAfter asks of the line ABOVE is
// that it is not indented: the last line of a function's body is, and a statement may well start right under it.)
static bool canStartStatementAt(const QStringList& lines, int at)
{
    if (at <= 0 || at >= lines.size()) return true;
    for (int j = at; j < lines.size(); ++j)
    {
        if (lines[j].trimmed().isEmpty()) continue;
        if (lines[j][0].isSpace()) return false;
        break;
    }
    const QString trimmed = lines[at - 1].trimmed();
    if (trimmed.endsWith(':') || trimmed.endsWith('\\') || trimmed.endsWith(',')) return false;
    int depth = 0;
    QChar quote;
    for (int i = 0; i < at; ++i)
    {
        const QString& s = lines[i];
        for (int k = 0; k < s.size(); ++k)
        {
            const QChar c = s[k];
            if (!quote.isNull())
            {
                if (c == '\\') ++k;
                else if (c == quote) quote = QChar();
                continue;
            }
            if (c == '#') break;
            if (c == '"' || c == '\'') quote = c;
            else if (c == '(' || c == '[' || c == '{') ++depth;
            else if (c == ')' || c == ']' || c == '}') --depth;
        }
        quote = QChar();
    }
    return depth <= 0;
}

void ScenePanel::setWorkPlane(bool active, QVector3D origin, QVector3D u, QVector3D v, float step)
{
    m_workPlaneActive = active;
    m_workPlaneOrigin = origin;
    m_workPlaneU = u;
    m_workPlaneV = v;
    m_workPlaneStep = step;
}

void ScenePanel::setSymmetry(FielDes::Symmetry symmetry, int)
{
    m_symmetryRequest = QJsonObject();
    m_symmetryAny = QJsonObject();
    auto vec = [](const QVector3D& a) { return QJsonArray{double(a.x()), double(a.y()), double(a.z())}; };
    QJsonArray elements;
    for (const SymmetryElement& e : symmetry.elements())
    {
        QJsonObject one;
        one["mirror"] = e.improper ? QJsonValue(vec(e.mirror)) : QJsonValue();
        one["turn"] = std::fabs(e.degrees) > 1e-4f ? QJsonValue(QJsonArray{vec(e.axis), double(e.degrees)}) : QJsonValue();
        elements.append(one);
    }
    // (the symmetry as it is, in use or not: linking the points of a shape to it does not need it to be in use)
    m_symmetryAny["centre"] = vec(symmetry.centre);
    m_symmetryAny["elements"] = elements;
    if (!symmetry.on) return;
    m_symmetryRequest["centre"] = vec(symmetry.centre);
    m_symmetryRequest["elements"] = elements;
}

bool ScenePanel::transformPointsInPlace(const QString& how, const QJsonArray& names, double scale)
{
    if (!m_support || !m_source || names.isEmpty()) return false;
    QJsonObject request;
    request["op"] = "points_transform";
    request["source"] = m_source();
    request["names"] = names;
    request["how"] = how;
    request["scale"] = scale;
    QString error;
    const QString answer = m_support("profile_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    if (answer.isEmpty())
    {
        notify(error.isEmpty() ? T("The points could not be edited") : error);
        return true;                                // (said: the operation is not made of the points as a model instead)
    }
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    QList<TextEdit> edits;
    for (const auto v : doc["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (edits.isEmpty()) return false;
    // (the text has changed: the scene is a run behind, as after every other edit of the tree -- see editPoints)
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, doc["label"].toString()));
    return true;
}

void ScenePanel::writeBodyPosition(const QJsonObject& body)
{
    if (!m_support || !m_source || !body.contains("var")) return;
    QJsonObject request;
    request["op"] = "body_position_write";
    request["source"] = m_source();
    request["body"] = body["var"].toString();
    QString error;
    const QString answer = m_support("profile_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    if (answer.isEmpty())
    {
        notify(error.isEmpty() ? T("The position could not be written.") : error);
        return;
    }
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    QList<TextEdit> edits;
    for (const auto v : doc["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (edits.isEmpty()) return;
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, doc["label"].toString()));
}

void ScenePanel::scheduleBodyPositions()
{
    const int generation = ++m_bodyGeneration;
    if (!m_scene["run_done"].toBool() || m_scene["errored"].toBool()) return;
    bool any = false;
    for (const auto v : m_scene["items"].toArray()) any = any || v.toObject().contains("position_sync");
    if (!any) return;
    QTimer::singleShot(700, this, [this, generation] { if (generation == m_bodyGeneration) applyBodyPositions(); });
}

void ScenePanel::applyBodyPositions()
{
    if (QGuiApplication::mouseButtons() != Qt::NoButton)
    {
        const int generation = ++m_bodyGeneration;
        QTimer::singleShot(500, this, [this, generation] { if (generation == m_bodyGeneration) applyBodyPositions(); });
        return;
    }
    QList<TextEdit> edits;
    QString label;
    for (const auto v : m_scene["items"].toArray())
    {
        const auto sync = v.toObject()["position_sync"].toObject();
        if (sync.isEmpty()) continue;
        for (const auto e : sync["edits"].toArray())
        {
            const auto a = e.toArray();
            if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
        }
        if (label.isEmpty()) label = sync["label"].toString();
    }
    if (edits.isEmpty()) return;
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, label));
}

bool ScenePanel::splitSharedPlane(const QString& plane, const QJsonArray& names)
{
    if (!m_support || !m_source || plane.isEmpty() || names.isEmpty()) return false;
    QJsonObject request;
    request["op"] = "split_plane";
    request["source"] = m_source();
    request["plane"] = plane;
    request["names"] = names;
    QString error;
    const QString answer = m_support("profile_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    if (answer.isEmpty())
    {
        notify(error.isEmpty() ? T("The symmetry plane could not be copied") : error);
        return false;
    }
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    QList<TextEdit> edits;
    for (const auto v : doc["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (edits.isEmpty()) return false;
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, doc["label"].toString()));
    notify(T("This symmetry plane is used by other bodies too: this body has a plane of its own now. Move or turn it again."));
    return true;
}

bool ScenePanel::linkSymmetryToSelection()
{
    if (!m_support || !m_source || m_activeSymVar.isEmpty() || m_symmetryAny.isEmpty()) return false;
    QJsonArray lines;
    for (const Model& m : selectedModels())
    {
        const QJsonObject item = m.item;
        const QString callee = item["callee"].toString();
        if (callee == "symmetry_planes" || callee == "symmetry_image" || callee == "symmetry_images" || !item.contains("display_line")) continue;
        lines.append(item["display_line"].toInt());
    }
    if (lines.isEmpty()) return false;
    QJsonObject symmetry = m_symmetryAny;
    symmetry["var"] = m_activeSymVar;
    QJsonObject request;
    request["op"] = "symmetry_add";
    request["source"] = m_source();
    request["lines"] = lines;
    request["symmetry"] = symmetry;
    QString error;
    const QString answer = m_support("profile_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    if (answer.isEmpty())
    {
        if (error.isEmpty() || error.contains("cannot be mirrored") || error.contains("nothing here can be mirrored") || error.contains("is in the symmetry")) return false;
        notify(error);
        return true;
    }
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    QList<TextEdit> edits;
    for (const auto v : doc["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (edits.isEmpty()) return false;
    // (the text has changed: the scene is a run behind, as after every other edit of the tree -- see editPoints)
    m_editPending = true;
    m_editClock.start();
    emit(editScript(edits, doc["label"].toString()));
    return true;
}

void ScenePanel::createSymmetry(FielDes::Symmetry s)
{
    auto vec = [](const QVector3D& a) { return QJsonArray{double(a.x()), double(a.y()), double(a.z())}; };
    m_symdefRequest = QJsonObject();
    m_symdefRequest["planes"] = s.count;
    m_symdefRequest["kind"] = s.kind == Symmetry::Turn ? "turn" : s.kind == Symmetry::Cube ? "cube" : s.kind == Symmetry::AxisAndAcross ? "across" : "axis";
    m_symdefRequest["centre"] = vec(s.centre);
    m_symdefRequest["axis"] = vec(s.c);
    m_symdefRequest["first"] = vec(s.a);
    createFromMenu("primitive", "symmetry_planes", s.centre, 10.0, -1, -1);
    m_symdefRequest = QJsonObject();
}

void ScenePanel::setSymmetryArguments(QStringList names, QStringList values)
{
    // The arguments of the call of the symmetry that is selected: `planes`, `kind`.  The call is edited where it stands (the library knows where its arguments are)
    const QJsonObject item = itemForVar(m_activeSymVar);
    if (item.isEmpty() || !m_support || !m_source || names.size() != values.size()) return;
    QJsonObject set;
    for (int i = 0; i < names.size(); ++i) set[names[i]] = values[i];
    QJsonObject request;
    request["source"] = m_source();
    request["var"] = m_activeSymVar;
    request["line"] = item["line"].toInt();
    request["set"] = set;
    QString error;
    const QString answer = m_support("call_edit", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
    if (answer.isEmpty())
    {
        notify(error.isEmpty() ? T("The symmetry's call cannot be changed here: edit the script.") : error);
        return;
    }
    QList<TextEdit> edits;
    for (const auto v : QJsonDocument::fromJson(answer.toUtf8()).object()["edits"].toArray())
    {
        const auto a = v.toArray();
        if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
    }
    if (!edits.isEmpty()) emit(editScript(edits, "Symmetry " + names.join(", ")));
}

void ScenePanel::updateActiveSymmetry()
{
    // The symmetry that is selected is the one that is used: the last one of the selection.  A model that is the images of another (`leg_images = symmetry_images(leg, mirror)`)
    // selected without a symmetry makes the one it was made in the one that is used: its planes are there, and what is made next is made at its images too -- it is how the
    // model was made, ready to be added to.  When none is, the one that was stays (it is used until the symmetry is turned off or it is deleted)
    QString chosen, madeIn;
    for (const Model& m : selectedModels())
    {
        if (symmetryModel(m.item) && m.item.contains("var"))
        {
            chosen = m.item["var"].toString();
            continue;
        }
        if (!symmetryImageModel(m.item)) continue;
        for (const auto iv : m.item["inputs"].toArray())
        {
            const auto in = iv.toObject();
            const QString name = in["name"].toString();
            if (in["deep"].toBool() || name.isEmpty()) continue;
            const QJsonObject source = itemForVar(name);
            if (!source.isEmpty() && symmetryModel(source)) madeIn = name;
        }
    }
    if (chosen.isEmpty()) chosen = madeIn;
    const bool another = !chosen.isEmpty() && chosen != m_activeSymVar;
    if (!chosen.isEmpty()) m_activeSymVar = chosen;
    QList<int> lines;
    if (!m_activeSymVar.isEmpty())
    {
        const QJsonObject item = itemForVar(m_activeSymVar);
        if (item.isEmpty() || !symmetryModel(item)) m_activeSymVar.clear();
        else lines = linesOf(item);
    }
    emit(activeSymmetryChanged(lines, another, m_activeSymVar));
}

void ScenePanel::setActiveSymmetry(const QString& var)
{
    m_activeSymVar = var;
    QList<int> lines;
    if (!m_activeSymVar.isEmpty())
    {
        const QJsonObject item = itemForVar(m_activeSymVar);
        if (item.isEmpty() || !symmetryModel(item)) m_activeSymVar.clear();
        else lines = linesOf(item);
    }
    emit(activeSymmetryChanged(lines, false, m_activeSymVar));
}

void ScenePanel::createPlaced(QString name, QList<QVector3D> points, bool smooth)
{
    QJsonArray list;
    QVector3D centre;
    for (const QVector3D& p : points)
    {
        list.append(QJsonArray{double(p.x()), double(p.y()), double(p.z())});
        centre += p;
    }
    if (!points.isEmpty()) centre /= float(points.size());
    m_placed = list;
    m_placedSmooth = smooth;
    createFromMenu("primitive", name, centre, 10.0, -1, -1);
    m_placed = QJsonArray();
}

void ScenePanel::previewFromMenu(QString kind, QString name, QVector3D point, double scale)
{
    const QVector<float> none;
    if (!m_support || (kind != "primitive" && kind != "operation") || m_previewSlow.contains(name))
    {
        emit previewReady(none, QVector<int>(), false);
        return;
    }
    // The same request the entry would make (menu_call), for the place and the size it would be made at, and no model: an entry that is made of models, or that is not complete
    // without a number of the user's, has nothing to show and the library says so -- every other entry is shown if it is quick to mesh (preview_mesh)
    QJsonObject request;
    request["kind"] = kind;
    request["name"] = name;
    request["x"] = point.x();
    request["y"] = point.y();
    request["z"] = point.z();
    request["scale"] = scale;
    if (kind == "primitive" && m_source) request["source"] = m_source();
    request["body"] = QString();
    request["other"] = QString();
    request["var"] = freeName(name);
    request["indent"] = 0;
    QElapsedTimer clock;
    clock.start();
    QString error;
    // (what an entry made at this place was asked before is not made again: the mouse goes over the same entries again and again)
    const QString memoryKey = QString("%1|%2|%3|%4|%5|%6").arg(kind, name).arg(double(point.x()), 0, 'f', 4).arg(double(point.y()), 0, 'f', 4).arg(double(point.z()), 0, 'f', 4).arg(scale, 0, 'f', 4);
    QString answer;
    if (m_previewMemory.contains(memoryKey))
    {
        answer = m_previewMemory.value(memoryKey);
    }
    else
    {
        answer = m_support("preview_mesh", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
        if (clock.elapsed() > 900) m_previewSlow.insert(name);
        if (m_previewMemory.size() > 24) m_previewMemory.clear();
        m_previewMemory.insert(memoryKey, answer);
    }
    static const bool timing = std::getenv("FIELDES_TIMING") != nullptr;
    if (timing)
        std::fprintf(stderr, "[preview] %s: %lld ms, %s%s\n", name.toUtf8().constData(), static_cast<long long>(clock.elapsed()),
                     answer.isEmpty() ? "nothing to show" : "shown", error.isEmpty() ? "" : (" (" + error.left(120) + ")").toUtf8().constData());
    if (answer.isEmpty())
    {
        emit previewReady(none, QVector<int>(), false);
        return;
    }
    const QJsonObject doc = QJsonDocument::fromJson(answer.toUtf8()).object();
    const QJsonArray v = doc["v"].toArray(), t = doc["t"].toArray();
    QVector<float> vertices;
    QVector<int> triangles;
    vertices.reserve(v.size());
    triangles.reserve(t.size());
    for (const auto x : v) vertices.append(float(x.toDouble()));
    for (const auto i : t) triangles.append(i.toInt());
    emit previewReady(vertices, triangles, doc["flat"].toBool());
}

void ScenePanel::createFromMenu(QString kind, QString name, QVector3D point, double scale, int line0, int generation)
{
    if (!m_support) return;
    // (what createPlaced is making: its own points, whatever is selected)
    const QJsonArray placed = m_placed;
    const QJsonObject symdef = m_symdefRequest;
    const bool placedSmooth = m_placedSmooth;
    const bool operation = kind == "operation";
    // A support, a load or another condition of a simulation, when several models are selected: the first is the body, the others are
    // where the condition is -- made of them like an operation (with one model selected, or none, it has a placeholder where it acts)
    // (only what IS selected, or the model the menu is on: see fitsOperands -- the last model of the script is for the operations)
    const QList<Model> picked = (kind == "primitive" && takesBodies(name) && placed.isEmpty()) ? operandsFor(line0, false) : QList<Model>();
    // ONE model that is a surface (a patch picked on a part) or a field (a distance, a ramp ...) is where the condition is: it is passed in as
    // the region, there is no body to name -- the condition acts where the part meets it.  (One body, or none: a placeholder)
    const auto regionKind = [](const QJsonObject& it) {
        const QString type = it["type"].toString();
        return type == "surface" || type == "field";
    };
    const bool regionOnly = picked.size() == 1 && regionKind(picked[0].item) && (line0 >= 0 || !selectedModels().isEmpty());
    const bool withBodies = picked.size() >= 2 || regionOnly || (kind == "primitive" && !picked.isEmpty() && fromSelection(name));
    if (operation && generation >= 0 && generation != m_generation && !selectedModels().isEmpty())
    {
        // The script was run again since the menu was opened (the edit that makes the selected models ready to be
        // dragged): the line it was opened on is another model's now.  A menu on one of several selected models stands
        // for the selection, so it is the selection
        line0 = -1;
    }
    if (m_editPending && m_editClock.elapsed() < 20000)
    {
        // The script is being edited to get the selected models ready to be dragged: the scene is a run behind the text,
        // and the lines it names would be the wrong ones.  It is done when the run is: on the selected models, which is
        // what a menu on one of them stands for (and what the click that opened it had just selected)
        m_afterRun = [=] {
            m_placed = placed;
            m_symdefRequest = symdef;
            m_placedSmooth = placedSmooth;
            createFromMenu(kind, name, point, scale,
                           (operation && !selectedModels().isEmpty()) || (withBodies && !regionOnly && selectedModels().size() >= 2) ? -1 : line0);
        };
        return;
    }
    const QString src = m_source ? m_source() : QString();
    QJsonObject target;
    QString body;
    int after = 0;
    QString other;
    QJsonObject bodyItem;           // (the model it is made for: the first selected; its extent is what a simulation is sized by)
    QJsonArray othersInfo;          // (what each of the others is: the menu writes a region, a condition or a material differently)
    bool bare = false;              // (an operation with nothing to work on -- a simulation or a lattice with nothing selected, an empty script: written at the insertion point or the end of the script, whole of placeholders)
    QStringList lockedNames;        // (the selected models that are locked: read-only, so the new statement holds a reference to each, as a drag does)
    QList<QJsonObject> hideItems;   // (the bodies an operation is made of, when it draws them itself: they are hidden once it is made -- see hides_inputs of the library)
    if (kind == "operation" || withBodies)
    {
        // What it works on: the model that was right-clicked, or the selected ones, in the order they were selected
        QList<Model> operands = operandsFor(line0, !(operation && isSimulation(name)));
        // (nothing selected, in the menu of empty space: the last model of the script is what the operation works on -- unless that is not what it takes, then it has none)
        if (operation && line0 < 0 && !operands.isEmpty() && selectedModels().isEmpty() && !fitsOperands(kind, name, line0)) operands.clear();
        QString hideError;
        const bool hidesBodies = kind == "operation" && m_support("hides_inputs", name, &hideError) == "1";
        auto isBody = [](const QString& t) { return t == "solid" || t == "profile" || t == "lattice" || t == "simulation"; };
        auto addHide = [&](const QJsonObject& it) {
            for (const QJsonObject& have : hideItems) if (keyOf(have) == keyOf(it)) return;
            hideItems << it;
        };
        for (const Model& m : operands)
        {
            // (a model that something is made of through the menu is held by reference -- `# shadow: name` on the statement -- whatever it is: it stays where it is, with its own row, and the
            // new statement shows a shadow of it.  Dragging it onto the operation's placeholder takes it in)
            if (m.item.contains("var")) lockedNames << m.item["var"].toString();
            if (!hidesBodies) continue;
            const QString t = m.item["type"].toString();
            if (isBody(t)) addHide(m.item);
            else if (t == "curve" && (name == "fillet" || name == "chamfer"))
            {
                for (const QString& in : directInputs(m.item))
                {
                    const QJsonObject b = itemForVar(in);
                    if (!b.isEmpty() && isBody(b["type"].toString())) addHide(b);
                }
            }
        }
        // Move, scale, rotate and mirror with POINTS selected change the points themselves (the points of a morph shape, a profile, a line), not a plain shape made of a point
        if (operation && !operands.isEmpty() && (name == "move" || name == "scale_xyz" || name == "rotate_z" || name == "rotate" || name == "mirror"))
        {
            bool allPoints = true;
            QJsonArray pointNames;
            for (const Model& m : operands)
            {
                if (m.item["type"].toString() != "point" || !m.item.contains("var")) { allPoints = false; break; }
                pointNames.append(m.item["var"].toString());
            }
            if (allPoints && transformPointsInPlace(name, pointNames, scale)) return;
        }
        if (operands.isEmpty() && operation)
        {
            // (an operation of nothing that is selected, or of a script with no model: every input is a placeholder, written at the insertion point or the end of the script)
            bare = true;
        }
        else if (operands.isEmpty())
        {
            notify(T("There is no model to apply %1 to.").arg(name));
            return;
        }
        const bool combining = withBodies || combines(name);
        if (!bare)
        {
            bodyItem = operands[0].item;
            target = operands[0].item;
            body = operands[0].source;
            after = operands[0].after;
        }
        if (regionOnly)
        {
            // (the one model is where the condition is: it goes in as the region, and there is no body)
            QJsonObject info;
            info["name"] = operands[0].source;
            info["type"] = operands[0].item["type"].toString();
            info["role"] = QString();
            info["cls"] = operands[0].item["cls"].toString();
            info["symmetry_image"] = operands[0].item["symmetry_image"].toBool();       // (what is the images of a model has no images of its own made)
            othersInfo.append(info);
            other = operands[0].source;
            body.clear();
            bodyItem = QJsonObject();
        }
        if (bare)
        {
            // (nothing is selected: no body, no other models)
        }
        else if (combining && operands.size() >= 2)
        {
            // Several models are selected: the first is what the operation works on, the others are what it
            // combines it with (union: all of them together; difference: the others taken from the first).  It is
            // written under the model that is defined last, so that every name it uses exists by then
            QStringList others;
            Model last = operands[0];
            for (int i = 0; i < operands.size(); ++i)
            {
                if (i > 0)
                {
                    others << operands[i].source;
                    QJsonObject info;
                    info["name"] = operands[i].source;
                    info["type"] = operands[i].item["type"].toString();
                    info["role"] = operands[i].item["condition_role"].toString();
                    info["cls"] = operands[i].item["cls"].toString();
                    info["symmetry_image"] = operands[i].item["symmetry_image"].toBool();       // (what is the images of a model has no images of its own made)
                    othersInfo.append(info);
                }
                if (operands[i].after > last.after) last = operands[i];
            }
            other = others.join(", ");
            target = last.item;
            after = last.after;
        }
        else if (combining && needsSecond(name))
        {
            // (one model: the operation takes the last other model of the script; one that takes others only if there are some,
            // like surface_from_bodies, is written with the one model)
            for (const auto v : m_scene["items"].toArray())
            {
                const auto o = v.toObject();
                if (o["failed"].toBool() || o["reassigned"].toBool() || o["kind"].toString() == "failed") continue;
                if (o.contains("var") && o["var"].toString() != target["var"].toString()) other = o["var"].toString();
            }
            if (!other.isEmpty()) lockedNames << other;                 // (held by reference too)
            // (no other model in the script: the library writes a placeholder where the second one goes)
        }
    }
    QJsonObject request;
    request["kind"] = kind;
    request["name"] = name;
    request["x"] = point.x();
    request["y"] = point.y();
    request["z"] = point.z();
    if (operation && name == "extrude")
    {
        const QList<Model> pulled = operandsFor(line0);
        const QJsonArray box = pulled.isEmpty() ? QJsonArray() : pulled[0].item["bounds"].toArray();
        double extent = 0.0;
        for (int k = 0; box.size() == 2 && k < 3 && k < box[0].toArray().size() && k < box[1].toArray().size(); ++k)
            extent = std::max(extent, box[1].toArray()[k].toDouble() - box[0].toArray()[k].toDouble());
        if (extent > 1e-6) scale = extent;
    }
    request["scale"] = scale;
    if (m_workPlaneActive && kind == "primitive")
    {
        // (a new model made while the work plane's view is open: where it is, and the plane's axes, which the points of a profile are laid out in)
        auto vec = [](const QVector3D& a) { return QJsonArray{double(a.x()), double(a.y()), double(a.z())}; };
        QJsonObject plane;
        plane["origin"] = vec(m_workPlaneOrigin);
        plane["u"] = vec(m_workPlaneU);
        plane["v"] = vec(m_workPlaneV);
        plane["step"] = double(m_workPlaneStep);
        request["plane"] = plane;
    }
    if (!placed.isEmpty())
    {
        request["points"] = placed;
        request["smooth"] = placedSmooth;
    }
    // (while the symmetry is on, what is made is made with its images: the library writes them under the model, see symmetry_creation)
    if ((kind == "primitive" || kind == "operation") && !m_symmetryRequest.isEmpty() && !m_activeSymVar.isEmpty() && name != "symmetry_planes")
    {
        QJsonObject used = m_symmetryRequest;
        used["var"] = m_activeSymVar;
        request["symmetry"] = used;
    }
    if (kind == "primitive" && name == "symmetry_planes" && !symdef.isEmpty()) request["symdef"] = symdef;
    // (a primitive of the user's own is written again with names the script has not got: it is given the names the script has)
    if (kind == "primitive" && m_source) request["source"] = m_source();
    request["body"] = body;
    request["other"] = other;
    if (!othersInfo.isEmpty()) request["others"] = othersInfo;
    if (!bodyItem.isEmpty())
    {
        // (what the first model selected is: a set of boundary conditions made for a part is the conditions of an analysis of that part)
        QJsonObject info;
        info["type"] = bodyItem["type"].toString();
        info["role"] = bodyItem["condition_role"].toString();
        info["cls"] = bodyItem["cls"].toString();
        info["symmetry_image"] = bodyItem["symmetry_image"].toBool();       // (what is the images of a model has no images of its own made)
        info["part"] = bodyItem["part_name"].toString();
        if (bodyItem.contains("path")) info["path"] = bodyItem["path"].toString();        // (an import: its file)
        request["body_info"] = info;
    }
    // (the variable the model will get: a function written above the call is named after it)
    const QString var = freeName(name == "symmetry_planes" ? QString("symmetry") : name);
    request["var"] = var;
    // (how far the statement is indented: the library lays the call out for that column)
    request["indent"] = ((kind == "operation" || withBodies) && !bare) ? int(indentOf(lineText(target["line"].toInt() - 1)).size()) : 0;
    const QJsonObject sized = bodyItem.isEmpty() ? target : bodyItem;
    if (sized["bounds"].toArray().size() == 2)             // (what a simulation lays its supports and loads on)
    {
        request["lo"] = sized["bounds"].toArray()[0];
        request["hi"] = sized["bounds"].toArray()[1];
    }
    QString error;
    QString call = m_support("menu_call", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)),
                             &error);
    if (call.isEmpty())
    {
        notify(T("Could not create %1").arg(name) + (error.isEmpty() ? QString() : ": " + error));
        return;
    }
    // The rest: the statement written under the model
    auto finish = [=](QString call) {
        // (the images of the model, if the symmetry is on, are written under its display line: see symmetry_creation.POST)
        static const QString postMark = "\n#@@@#\n";
        QString post;
        const int postAt = call.indexOf(postMark);
        if (postAt >= 0)
        {
            post = call.mid(postAt + postMark.size());
            while (post.endsWith('\n')) post.chop(1);
            call = call.left(postAt);
        }
        const QString images = post.isEmpty() ? QString() : "\n" + post;
        // (a template may write a function above the call, for the user to put their own logic in: see menu_catalog.PRELUDE)
        static const QString preludeMark = "\n#@@#\n";
        const int cut = call.indexOf(preludeMark);
        const QString prelude = cut >= 0 ? call.left(cut) : QString();
        // (a block of plain Python -- the Python menu -- is written as its code is: no name, no line that shows it; it is no model)
        const bool plain = kind == "python";
        QString statement = plain ? call : (cut >= 0 ? prelude + "\n" : QString()) + var + " = " + (cut >= 0 ? call.mid(cut + preludeMark.size()) : call);
        const QString tail = plain ? QString() : "\n" + var + images;
        // (a locked model the call is made of is held by reference: `# shadow: name` on the statement's last line, so it stays where it is
        // and is not made part of the call)
        for (const QString& locked : lockedNames)
        {
            if (!QRegularExpression("\\b" + QRegularExpression::escape(locked) + "\\b").match(call).hasMatch()) continue;
            const int cutAt = statement.lastIndexOf('\n');
            statement = (cutAt >= 0 ? statement.left(cutAt + 1) : QString()) + markShadow(statement.mid(cutAt + 1), locked);
        }

        // The library's functions are in scope with `from fieldes import *`
        static const QRegularExpression starImport(R"(^\s*from\s+fieldes\s+import\s+\*)", QRegularExpression::MultilineOption);
        const QString star = (plain || starImport.match(src).hasMatch()) ? QString() : QString("from fieldes import *\n\n");

        QList<TextEdit> edits;
        int cursorAfter = -1;               // (written at the insertion point: the text cursor of the editor goes under what was written, as it does in any editor, so that the next thing lands under it)
        if ((kind == "operation" || withBodies) && !bare)
        {
            // Under the definition of the model, with a line showing the result
            const QString indent = indentOf(lineText(target["line"].toInt() - 1));
            const QString last = lineText(after);
            QString indentedImages = images;                    // (the images of what the operation made, with the symmetry on: under its display line)
            indentedImages.replace("\n", "\n" + indent);
            edits << TextEdit{after, int(last.size()), after, int(last.size()),
                              "\n" + indent + statement + "\n" + indent + var + indentedImages};
            if (!star.isEmpty()) edits << TextEdit{0, 0, 0, 0, star};
            // (the bodies it is made of are hidden: the line that shows each becomes `# hidden: name`, in the same edit, so that one undo takes it back with the operation)
            for (const QJsonObject& it : hideItems) visibilityEdit(it, false, edits);
        }
        else if (line0 >= 0 && line0 < src.split('\n').size() && canInsertAfter(src.split('\n'), line0))
        {
            // (a menu of the text editor opened on a line that is no model: what it makes goes under that line)
            const QString at = src.split('\n')[line0];
            edits << TextEdit{line0, int(at.size()), line0, int(at.size()), "\n" + statement + tail};
            if (!star.isEmpty()) edits << TextEdit{0, 0, 0, 0, star};
        }
        else if (const int at = insertionLine(src.split('\n')); at >= 0)
        {
            // At the insertion point (a gap of the tree that was clicked, or where the text cursor of the editor is): above the row the point is above, so that what is added next lands under
            // this -- the point stays above the same row
            QString text = statement + tail + "\n\n";
            if (at == 0 && !star.isEmpty()) text = star + text;
            edits << TextEdit{at, 0, at, 0, text};
            if (at > 0 && !star.isEmpty()) edits << TextEdit{0, 0, 0, 0, star};
            shiftInsertKey(int(text.count('\n')) + (at > 0 && !star.isEmpty() ? int(star.count('\n')) : 0));
            cursorAfter = at + int(text.count('\n')) + (at > 0 && !star.isEmpty() ? int(star.count('\n')) : 0);
        }
        else
        {
            // At the end of the script
            const QStringList lines = src.split('\n');
            int last = int(lines.size()) - 1;
            while (last >= 0 && lines[last].trimmed().isEmpty()) --last;
            if (last < 0) edits << TextEdit{0, 0, lines.isEmpty() ? 0 : int(lines.size()) - 1,
                                            lines.isEmpty() ? 0 : int(lines.last().size()),
                                            star + statement + tail + "\n"};
            else
            {
                edits << TextEdit{last, int(lines[last].size()), last, int(lines[last].size()),
                                  "\n\n" + statement + tail};
                if (!star.isEmpty()) edits << TextEdit{0, 0, 0, 0, star};
            }
        }
        // A profile made of selected points lies in the plane of the first three that are not on a line: the others are put onto it, by the numbers
        // written in their point(...) -- in the same edit, so that one undo takes both back
        if (kind == "primitive" && name == "profile" && withBodies)
        {
            QJsonObject snap;
            snap["op"] = "snap";
            snap["source"] = src;
            snap["call"] = call;
            QString snapError;
            const QString moved = m_support("profile_edit", QString::fromUtf8(QJsonDocument(snap).toJson(QJsonDocument::Compact)), &snapError);
            if (!moved.isEmpty())
            {
                for (const auto v : QJsonDocument::fromJson(moved.toUtf8()).object()["edits"].toArray())
                {
                    const auto a = v.toArray();
                    if (a.size() == 5) edits << TextEdit{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toString()};
                }
            }
        }
        m_selectNew = plain ? QString() : var;
        m_selectNewTries = 0;
        emit(editScript(edits, (plain ? "Add Python " : kind == "primitive" ? "New " : "Add ") + name));
        if (cursorAfter >= 0) emit(insertionChosen(cursorAfter, false));
    };
    // (nothing is asked: the call is written with every argument in it -- what it needs as a placeholder, the rest with its defaults -- and
    // changed in the code editor)
    finish(call);
}

void ScenePanel::toggleIsolation()
{
    if (deferEdit([this] { toggleIsolation(); }, T("isolating the selected models"))) return;
    // What is selected now: the models that stay shown (all the selected ones), and their names
    QSet<QString> keep;
    QStringList names;
    QStringList selectedKeys;
    QList<QTreeWidgetItem*> rows = m_tree->selectedItems();
    if (rows.isEmpty() && m_tree->currentItem()) rows << m_tree->currentItem();
    for (auto row : rows)
    {
        const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
        selectedKeys << row->data(COL_NAME, ROLE_KEY).toString();
        // (a model: a variable, or an expression that is shown.  The row of a part that is in the script stands for its model, as
        // for every other key; a file that was imported -- the assembly -- is not one: its parts are)
        const QJsonObject it = (type == "item" || type == "part") ? modelOfRow(row) : QJsonObject();
        if (!it.isEmpty())
        {
            keep << keyOf(it);
            names << (it.contains("var") ? it["var"].toString() : it["label"].toString());
        }
    }
    selectedKeys.sort();
    const QString selectedKey = selectedKeys.join('|');
    const QString name = names.join(", ");

    // Isolated already, and the same model still selected (or nothing to isolate): everything shown before comes back
    const bool restore = m_isolated && (keep.isEmpty() || selectedKey == m_isolatedKey);
    if (!restore && keep.isEmpty())
    {
        notify(T("Select a model in the tree, then press I to show only it."));
        return;
    }
    QList<TextEdit> edits;
    const QSet<QString> shown = restore ? m_isolateRestore : keep;
    QSet<QString> visibleNow;
    m_lineMismatch.clear();
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        const QString kind = o["kind"].toString();
        if (o["failed"].toBool() || kind == "failed") continue;
        if (!(o.contains("var") || kind == "display")) continue;
        if (o["visible"].toBool()) visibleNow << keyOf(o);
        visibilityEdit(o, shown.contains(keyOf(o)), edits);
    }
    // (a line that is not the one the rows say: nothing is written, and the isolation is not begun or ended)
    if (!m_lineMismatch.isEmpty()) { refuseOutOfDate(); return; }
    if (restore)
    {
        m_isolated = false;
        m_isolateRestore.clear();
        m_isolatedKey.clear();
        m_isolatedName.clear();
    }
    else
    {
        // (isolating another model while isolated keeps what was shown before the first isolation)
        if (!m_isolated) m_isolateRestore = visibleNow;
        m_isolated = true;
        m_isolatedKey = selectedKey;
        m_isolatedName = name;
    }
    if (!edits.isEmpty())
    {
        m_prepareAgain = true;      // (the model that is shown now is made ready to be dragged -- its gizmo line, the numbers of its surfaces)
        emit(editScript(edits, restore ? QString("Show everything again") : "Isolate " + name));
    }
    else
        rebuild();      // (nothing to change in the script: the note only)
}

////////////////////////////////////////////////////////////////////////////////
// Drag and drop, and the rows as text

QString ScenePanel::dumpRows() const
{
    QString out;
    std::function<void(QTreeWidgetItem*, int)> walk = [&](QTreeWidgetItem* r, int depth) {
        const QString type = r->data(COL_NAME, ROLE_TYPE).toString();
        const auto it = r->data(COL_NAME, ROLE_ITEM).toJsonObject();
        out += QString(depth * 2, ' ') + r->text(COL_NAME);
        if (!r->icon(COL_DOT).isNull()) out += "  [orange dot: " + r->toolTip(COL_DOT) + "]";
        if (type == "item")
        {
            const QString t = it["type"].toString();
            if (!t.isEmpty()) out += "  [" + t + (it.contains("block") ? "+block" : "") + "]";
            if (!(r->flags() & Qt::ItemIsDragEnabled)) out += " (fixed)";
        }
        else if (type == "dep") out += "  [uses]";
        else if (type == "hole") out += "  [placeholder]";
        else if (type == "arg") out += "  [argument]";
        else if (type == "section") out += "  [section]";
        else if (type == "python") out += "  [python block]";
        else if (type == "pychild") out += "  [python, locked]";
        else if (type == "bcgroup")
            out += QString("  [conditions of %1, eye %2]").arg(it["var"].toString(), r->icon(COL_EYE).isNull() ? "none" : r->data(COL_EYE, Qt::UserRole).toBool() ? "on" : "off");
        if (r->childCount() > 0 && !r->isExpanded()) out += "  {closed}";
        out += "\n";
        for (int k = 0; k < r->childCount(); ++k) walk(r->child(k), depth + 1);
    };
    for (int k = 0; k < m_tree->topLevelItemCount(); ++k) walk(m_tree->topLevelItem(k), 0);
    if (!m_note->text().isEmpty()) out += "note: " + m_note->text() + "\n";
    return out;
}

void ScenePanel::debugShiftLines(int delta, bool blocks)
{
    QJsonArray items = m_scene["items"].toArray();
    for (int i = 0; i < items.size(); ++i)
    {
        QJsonObject o = items[i].toObject();
        if (!blocks)
        {
            for (const char* key : {"display_line", "hidden_line"})
            {
                if (o.contains(key)) o[key] = o[key].toInt() + delta;
            }
        }
        else
        {
            // (the lines of the statements that edit a model: lock, gizmo, handles, the render cache, its resolution)
            for (const char* key : {"locked", "gizmo", "handles", "cache", "cache_off", "custom_resolution"})
            {
                if (!o.contains(key)) continue;
                QJsonObject b = o[key].toObject();
                b["line"] = b["line"].toInt() + delta;
                b["end_line"] = b["end_line"].toInt() + delta;
                o[key] = b;
            }
        }
        items[i] = o;
    }
    m_scene["items"] = items;
    rebuild();
}

QString ScenePanel::dumpState() const
{
    QString out;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* r = *i;
        if (r->data(COL_NAME, ROLE_TYPE).toString() != "item") continue;
        const auto it = r->data(COL_NAME, ROLE_ITEM).toJsonObject();
        if (!it.contains("var")) continue;
        out += QString("%1 line=%2-%3 display=%4 hidden=%5 visible=%6 locked=%7 cache_off=%8 mode=%9 | eye=%10 lock=%11 gizmo=%12\n")
                   .arg(it["var"].toString())
                   .arg(it["line"].toInt()).arg(it["end_line"].toInt())
                   .arg(it["display_line"].toInt()).arg(it["hidden_line"].toInt())
                   .arg(it["visible"].toBool() ? 1 : 0)
                   .arg(it.contains("locked") ? it["locked"].toObject()["line"].toInt() : 0)
                   .arg(it.contains("cache_off") ? it["cache_off"].toObject()["line"].toInt() : 0)
                   .arg(it["mode"].toString())
                   .arg(r->data(COL_EYE, Qt::UserRole).toBool() ? "on" : "off")
                   .arg(r->toolTip(COL_LOCK).startsWith("Locked") ? "locked" : "unlocked")
                   .arg(r->toolTip(COL_GIZMO).section(" ", 1, 2));
    }
    out += QString("state: predicted=%1 pending=%2 partial=%3 stale=%4\n")
               .arg(m_predicted ? 1 : 0).arg(m_rebuildPending ? 1 : 0).arg(0).arg(sceneIsStale() ? 1 : 0);
    return out;
}

QList<QJsonObject> ScenePanel::draggedModels() const
{
    // The selected models that can be moved, in the order they were selected
    QHash<QString, QJsonObject> byKey;
    for (auto row : m_tree->selectedItems())
    {
        const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
        if ((type != "item" && type != "part") || !(row->flags() & Qt::ItemIsDragEnabled)) continue;
        // (the row of a part of an import that is a model of the script stands for that model)
        const QJsonObject model = type == "part" ? modelOfRow(row) : row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        if (model.isEmpty()) continue;
        byKey[row->data(COL_NAME, ROLE_KEY).toString()] = model;
    }
    QList<QJsonObject> out;
    for (const QString& k : m_selectOrder)
    {
        if (byKey.contains(k)) out << byKey.take(k);
    }
    QList<QJsonObject> rest = byKey.values();
    std::sort(rest.begin(), rest.end(), [](const QJsonObject& a, const QJsonObject& b) { return a["line"].toInt() < b["line"].toInt(); });
    return out + rest;
}

bool ScenePanel::takesInput(const QJsonObject& m) const
{
    // A model made by a call that is given models (or any number of them) can be given another
    if (!m.contains("var") || m["failed"].toBool() || m["kind"].toString() == "failed" || m["kind"].toString() == "import")
        return false;
    return !m["inputs"].toArray().isEmpty() || m["variadic"].toBool();
}

bool ScenePanel::takesNumber(const QJsonObject& m) const
{
    if (!m.contains("var") || m["failed"].toBool() || m["kind"].toString() == "failed" || m["kind"].toString() == "import")
        return false;
    return !m["numbers"].toArray().isEmpty();
}

bool ScenePanel::takesPoint(const QJsonObject& m) const
{
    if (!m.contains("var") || m["failed"].toBool() || m["kind"].toString() == "failed" || m["kind"].toString() == "import")
        return false;
    return !m["points"].toArray().isEmpty();
}

QJsonObject ScenePanel::itemBefore(const QString& var, int line) const
{
    QJsonObject best;
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["var"].toString() == var && o["line"].toInt() < line) best = o;
    }
    return best;
}

bool ScenePanel::dependsOn(const QJsonObject& model, const QJsonObject& on) const
{
    QSet<QString> seen;
    std::function<bool(const QJsonObject&)> walk = [&](const QJsonObject& m) {
        for (const auto d : m["deps"].toArray())
        {
            const QJsonObject dep = itemBefore(d.toString(), m["line"].toInt());
            if (dep.isEmpty() || seen.contains(keyOf(dep))) continue;
            if (keyOf(dep) == keyOf(on)) return true;
            seen.insert(keyOf(dep));
            if (walk(dep)) return true;
        }
        return false;
    };
    return walk(model);
}

// What a model is for the kinds a call takes (the library's: see menu_catalog._tag): its kind, for a condition the input it goes in, for a material whether it is a fluid
static QString modelKindTag(const QJsonObject& m)
{
    const QString kind = m["type"].toString();
    if (kind == "conditions")
    {
        const QString role = m["condition_role"].toString();
        return role.isEmpty() ? QString("conditions") : role;
    }
    if (kind == "material") return m["cls"].toString() == "Fluid" ? QString("fluid") : QString("material");
    return kind;
}

// Kinds of model in words, for the reason a drop is refused (many kinds at once -- everything geometric -- is said once)
static QString kindWords(const QStringList& kinds)
{
    if (kinds.size() > 4) return T("a solid, a 2D shape, a curve, a point, a field or the like");
    QStringList words;
    for (const QString& k : kinds)
    {
        QString w;
        if (k == "solid") w = T("a solid");
        else if (k == "profile") w = T("a 2D shape");
        else if (k == "curve") w = T("a curve");
        else if (k == "point") w = T("a point");
        else if (k == "field") w = T("a field");
        else if (k == "surface") w = T("a surface");
        else if (k == "lattice") w = T("a lattice");
        else if (k == "import") w = T("an imported part");
        else if (k == "simulation") w = T("an analysis");
        else if (k == "material") w = T("a material");
        else if (k == "fluid") w = T("a fluid");
        else if (k == "points") w = T("points");
        else if (k == "cell") w = T("a lattice cell");
        else w = T("a condition");
        if (!words.contains(w)) words << w;
    }
    return words.join(T(" or "));
}

ScenePanel::OnPlan ScenePanel::planFill(const QList<QJsonObject>& models, const QJsonObject& stmt, int which) const
{
    // The statement has a placeholder (`...`) where an argument goes: the model dropped takes its place when it is of a kind the place takes -- what the library says of the call
    // (`path_extrude` takes a 2D shape there and a curve or points here); where it says nothing the run says if the model does not fit.  Nothing is asked
    OnPlan p;
    QStringList names;
    for (const auto& m : models) names << m["var"].toString();
    const QString sname = stmt["var"].toString();
    const QJsonArray holes = stmt["holes"].toArray();
    if (which < 0 || which >= holes.size())
    {
        p.why = T("'%1' has no placeholder to put a model in.").arg(sname);
        return p;
    }
    const QJsonObject hole = holes[which].toObject();
    const bool listed = hole["list"].toBool();           // (an input that takes conditions: one, or a list of them)
    const bool ofModels = listed && hole["of"].toString() == QLatin1String("models");
    const QString slot = hole["param"].toString();
    if (listed && !ofModels)
    {
        for (const auto& m : models)
        {
            if (m["type"].toString() != "conditions")
            {
                p.why = T("%1 takes conditions: '%2' is not one. Make one of it first (the Engineering menu: New support or load, New thermal condition, "
                          "New flow condition).").arg(slot, m["var"].toString());
                return p;
            }
            if (m["condition_role"].toString() != slot)
            {
                const QString role = m["condition_role"].toString();
                p.why = T("'%1' goes in %2=, not in %3=.").arg(m["var"].toString(), role.isEmpty() ? T("another input") : role, slot);
                return p;
            }
        }
    }
    else if (!listed && models.size() > 1)
    {
        p.why = T("A placeholder takes one model: drop one of %1 on it.").arg("'" + names.join("', '") + "'");
        return p;
    }
    // (a place that takes certain kinds of model only: another kind is not put there, whatever the run would say of it)
    const QJsonArray accepts = hole["accepts"].toArray();
    if ((!listed || ofModels) && !accepts.isEmpty())
    {
        QStringList kinds;
        for (const auto a : accepts) kinds << a.toString();
        for (const auto& m : models)
        {
            const QString tag = modelKindTag(m);
            if (tag.isEmpty() || kinds.contains(tag)) continue;
            p.why = T("The %1 of %2() takes %3: '%4' is %5, so it does not go there.")
                        .arg(slot, hole["callee"].toString(), kindWords(kinds), m["var"].toString(), kindWords(QStringList{tag}));
            return p;
        }
    }
    for (const auto& m : models)
    {
        if (m["var"].toString() == sname || dependsOn(m, stmt))
        {
            p.why = T("'%1' is made of '%2', so it cannot also be one of its arguments: that would be a loop.").arg(m["var"].toString(), sname);
            return p;
        }
    }
    p.ok = true;
    p.replace = holes[which].toObject()["span"].toArray();
    p.text = listed ? "[" + names.join(", ") + "]" : names[0];
    p.what = T("Use %1 in place of a placeholder of %2").arg(names.join(", "), sname);
    return p;
}

ScenePanel::OnPlan ScenePanel::planDropOn(const QList<QJsonObject>& models, const QJsonObject& target) const
{
    // What a drop ON an operation does: never a question.  A model becomes one more argument of an operation that takes any number
    // of them; an operation that works on exactly one model gives its place to the dropped one; a field takes the place of the
    // first plain number of the call.  Anything else cannot be done, and the reason is given
    OnPlan p;
    QStringList names;
    for (const auto& m : models) names << m["var"].toString();
    const QString tname = target["var"].toString();
    const QString fn = target["callee"].toString();
    const QString fnText = fn.isEmpty() ? T("its call") : fn + "()";
    const QString quoted = "'" + names.join("', '") + "'";
    for (const auto& m : models)
    {
        if (dependsOn(m, target))
        {
            p.why = T("'%1' is made of '%2', directly or through other models, so it cannot also be "
                    "one of its arguments: that would be a loop ('%2' needs '%1' to be built, and '%1' would need '%2').")
                        .arg(m["var"].toString(), tname);
            return p;
        }
    }
    {
        QStringList marked, held;
        for (const auto sv : target["shadows"].toArray()) marked << sv.toString();
        for (const auto iv : target["inputs"].toArray())
        {
            const auto in = iv.toObject();
            if (in["deep"].toBool() || in.contains("keyword")) continue;
            held << in["name"].toString();
        }
        bool onlyReference = !models.isEmpty();
        for (const auto& m : models)
            onlyReference = onlyReference && held.contains(m["var"].toString()) && marked.contains(m["var"].toString()) && !m.contains("owner");
        if (onlyReference)
        {
            p.ok = true;
            p.own = true;
            p.what = (names.size() > 1 ? T("Move %1 into %2: they are its own now") : T("Move %1 into %2: it is its own now"))
                         .arg(names.join(", "), tname);
            return p;
        }
    }
    // (dropped on a statement that has placeholders: a model takes the first of them.  Conditions go in the inputs of their kinds -- the
    // placeholders among them -- one kind at a time, or all at once)
    bool onlyConditions = !models.isEmpty();
    for (const auto& m : models) onlyConditions = onlyConditions && m["type"].toString() == "conditions";
    if (target["hole"].toBool() && !onlyConditions) return planFill(models, target, 0);
    const QJsonArray inputs = target["inputs"].toArray();
    if (regionDrop(target, models))
    {
        const QJsonObject callSlots = target["slots"].toObject();
        const QJsonObject given = callSlots["args"].toObject();
        // The region: a condition takes any number of them, one argument after the other, so the models dropped are more arguments
        // (`fixed(a)` + b -> `fixed(a, b)`).  The box the menu made for it (`fixed_1_region`) is swapped for them
        const QJsonArray regs = target["region_args"].toArray();
        QStringList written;
        for (const auto rv : regs) written << rv.toObject()["text"].toString().trimmed();
        for (const QString& n : names)
        {
            for (const QString& w : written)
            {
                if (QRegularExpression("\\b" + QRegularExpression::escape(n) + "\\b").match(w).hasMatch())
                {
                    p.why = T("'%1' is already part of the region of '%2' (%3), so dropping it here changes nothing.").arg(n, tname, w);
                    return p;
                }
            }
        }
        static const QRegularExpression identifier(R"(^[A-Za-z_]\w*$)");
        p.ok = true;
        if (regs.size() == 1 && identifier.match(written[0]).hasMatch() && written[0].endsWith("_region"))
        {
            p.replace = regs[0].toObject()["span"].toArray();
            p.text = names.join(", ");
            p.what = T("Use %1 as the region of %2 (in place of its box %3)").arg(names.join(", "), tname, written[0]);
        }
        else
        {
            p.after = regs.last().toObject()["span"].toArray();
            p.text = names.join(", ");
            p.what = T("Add %1 to the regions of %2").arg(names.join(", "), tname);
        }
        return p;
    }
    // A material or a condition goes where an analysis asks for one: in place of the one it is given, or as the argument it is
    // not given yet (`material=`, `conditions=`, or the list of supports and loads).  Never a question
    {
        const auto allOfType = [&](const char* type) {
            for (const auto& m : models) if (m["type"].toString() != type) return false;
            return !models.isEmpty();
        };
        const QJsonObject callSlots = target["slots"].toObject();
        const QJsonObject given = callSlots["args"].toObject();
        const auto hasParam = [&](const QString& name) {
            for (const auto pv : callSlots["params"].toArray()) if (pv.toString() == name) return true;
            return false;
        };
        // (written in place of the argument the call has, or as a keyword after its last argument)
        const auto place = [&](const QString& param, const QString& text, const QString& what) {
            const QJsonObject cur = given[param].toObject();
            p.ok = true;
            if (!cur.isEmpty()) p.replace = cur["span"].toArray();
            else p.after = callSlots["last"].toArray();
            p.text = cur.isEmpty() ? param + "=" + text : text;
            p.what = what;
            return p;
        };
        if (allOfType("material"))
        {
            if (models.size() > 1)
            {
                p.why = T("An analysis is made of one material (or one fluid): drop one of %1 on it.").arg(quoted);
                return p;
            }
            const QString param = hasParam("material") ? "material" : hasParam("fluid") ? "fluid" : QString();
            if (param.isEmpty())
            {
                p.why = T("'%1' is made by %2, which is not given a material or a fluid: the analyses are "
                        "(static_analysis(part, supports, loads, material=steel), fluid_analysis(body, domain, inlets, outlets, boundaries, fluid=water)).")
                            .arg(tname, fnText);
                return p;
            }
            if (given[param].toObject()["text"].toString() == names[0])
            {
                p.why = T("'%1' is already the %2 of '%3', so dropping it here changes nothing.").arg(names[0], T(param), tname);
                return p;
            }
            return place(param, names[0], T("Use %1 as the %2 of %3").arg(names[0], T(param), tname));
        }
        if (allOfType("conditions"))
        {
            // Every kind of condition is an input of its own, named like the kind (supports, loads, inlets ...: the model says which in
            // its `condition_role`).  The conditions go into the input of their kind, as a list -- all of them at once when they are of
            // one kind, an input that is a placeholder or has one item or a list written in the call alike -- and conditions of several
            // kinds each go to theirs, in the one edit: the simulation takes them all, or the drop says why it cannot
            QStringList roles;
            QHash<QString, QStringList> namesOf;
            for (const auto& m : models)
            {
                const QString r = m["condition_role"].toString();
                if (!roles.contains(r)) roles << r;
                namesOf[r] << m["var"].toString();
            }
            struct Put { QString role, text, list; QJsonArray replace, after; };
            QList<Put> puts;
            QString nothing;                                // (why a kind adds nothing: all of it is in the call already)
            for (const QString& role : roles)
            {
                if (role.isEmpty() || !hasParam(role))
                {
                    p.why = T("'%1' is made by %2, which has no input for %3: they go in an analysis that takes them.")
                                .arg(tname, fnText, role.isEmpty() ? T("conditions") : role);
                    return p;
                }
                const QJsonObject cur = given[role].toObject();
                const QString curText = cur["text"].toString().trimmed();
                QStringList have;                           // (what the input holds already: a list written in the call, or one name)
                if (curText.startsWith('[') && curText.endsWith(']') && !curText.contains('('))
                    for (const QString& h : curText.mid(1, curText.size() - 2).split(',', Qt::SkipEmptyParts)) have << h.trimmed();
                else if (!curText.isEmpty() && curText != "...")
                    have << curText;
                QStringList added;
                for (const QString& n : namesOf[role])
                    if (!have.contains(n)) added << n;
                if (added.isEmpty())
                {
                    nothing = T("%1 is already in the %2 of '%3', so dropping it here changes nothing.")
                                  .arg("'" + namesOf[role].join("', '") + "'", role, tname);
                    continue;
                }
                Put put;
                put.role = role;
                put.list = added.join(", ");
                if (cur.isEmpty())
                {
                    put.after = callSlots["last"].toArray();
                    put.text = role + "=[" + put.list + "]";
                }
                else if (curText == "..." || curText == "[]")
                {
                    put.replace = cur["span"].toArray();
                    put.text = "[" + put.list + "]";
                }
                else if (cur["list"].toBool() && cur.contains("last"))
                {
                    put.after = cur["last"].toArray();
                    put.text = put.list;
                }
                else if (have.size() == 1 && curText == have[0])
                {
                    put.replace = cur["span"].toArray();        // (one condition written: it becomes the list with the new ones)
                    put.text = "[" + curText + ", " + put.list + "]";
                }
                else
                {
                    p.why = T("The %1 of '%2' is given as %3, which is neither a condition nor a list of them written in the call: "
                              "write the list in the script.").arg(role, tname, curText);
                    return p;
                }
                puts << put;
            }
            if (puts.isEmpty())
            {
                p.why = nothing;
                return p;
            }
            // (several new keywords after the call's last argument are one place: `, inlets=[a], boundaries=[b]`)
            QList<Put> places;
            for (const Put& put : puts)
            {
                bool merged = false;
                if (put.replace.isEmpty())
                    for (Put& q : places)
                        if (q.replace.isEmpty() && q.after == put.after)
                        {
                            q.text += ", " + put.text;
                            merged = true;
                            break;
                        }
                if (!merged) places << put;
            }
            p.ok = true;
            p.after = places[0].after;
            p.replace = places[0].replace;
            p.text = places[0].text;
            for (int k = 1; k < places.size(); ++k) p.more << OnPlan::Piece{places[k].replace, places[k].after, places[k].text};
            QStringList kinds, all;
            for (const Put& put : puts) { kinds << put.role; all << put.list; }
            p.what = T("Add %1 to the %2 of %3").arg(all.join(", "), kinds.join(", "), tname);
            return p;
        }
    }
    if (allPoints(models) && models.size() == 1)
    {
        // A point is the position wherever one is asked for: it takes the place of another point the call is given, or else of the
        // first position written as a tuple of numbers; a call with neither is left to the rules for models below
        QJsonObject slot;
        for (const auto iv : inputs)
        {
            const auto in = iv.toObject();
            if (in["deep"].toBool() || in.contains("keyword") || in["in_list"].toBool()) continue;
            if (itemBefore(in["name"].toString(), target["line"].toInt())["type"].toString() != "point") continue;
            if (in["name"].toString() == names[0])
            {
                p.why = T("'%1' is already the point '%2' is given, so dropping it here changes nothing.").arg(names[0], tname);
                return p;
            }
            p.ok = true;
            p.replace = in["span"].toArray();
            p.text = names[0];
            p.what = T("Use %1 in place of %2 in %3").arg(names[0], in["name"].toString(), tname);
            return p;
        }
        const QJsonArray points = target["points"].toArray();
        if (!points.isEmpty())
        {
            slot = points[0].toObject();
            p.ok = true;
            p.replace = slot["span"].toArray();
            // (a position of a flat shape has two coordinates: the point gives its x and y)
            p.text = slot["dims"].toInt() == 2 ? "(" + names[0] + ".x, " + names[0] + ".y)" : names[0];
            p.what = T("Use %1 instead of %2 (%3) in %4").arg(names[0], slot["text"].toString(), slot["label"].toString(), tname);
            return p;
        }
    }
    if (allFields(models))
    {
        if (models.size() > 1)
        {
            p.why = T("A field takes the place of one number in a call, so one field can be dropped at a time (%1 are several).").arg(quoted);
            return p;
        }
        QJsonObject slot;
        QStringList counts;
        for (const auto nv : target["numbers"].toArray())
        {
            const auto n = nv.toObject();
            if (n["label"].toString().contains('[')) continue;          // (an element of a tuple: a corner, a centre)
            if (n["discrete"].toBool())
            {
                counts << n["label"].toString() + " = " + n["text"].toString();
                continue;                                               // (a count: whole numbers only)
            }
            slot = n;
            break;
        }
        if (slot.isEmpty())
        {
            p.why = counts.isEmpty()
                ? T("'%1' has no plain number in %2 for a field to take the place of: its numbers are written inside "
                  "tuples (a corner, a centre), where a field cannot go by a drop. Write the field into the call in the script.")
                      .arg(tname, fnText)
                : T("The only plain numbers in %1 of '%2' are counts (%3), and a count is a whole "
                  "number: a field has a different value at every point, so it cannot say how many. A field can take the place of a length, "
                  "an angle or a strength, not of a count.").arg(fnText, tname, counts.join(", "));
            return p;
        }
        p.ok = true;
        p.replace = slot["span"].toArray();
        p.text = names[0];
        p.what = T("Use %1 instead of %2 (%3) in %4").arg(names[0], slot["text"].toString(), slot["label"].toString(), tname);
        return p;
    }
    // A model that is not of a kind the call works on is no argument of it (`path_extrude` works on a 2D shape and a curve, an offset on geometry -- not on a material or a
    // condition): what the library says of the call.  Where it says nothing, the run says if the model does not fit
    {
        const QJsonArray takes = target["takes"].toArray();
        if (!takes.isEmpty())
        {
            QStringList kinds;
            for (const auto k : takes) kinds << k.toString();
            for (const auto& m : models)
            {
                const QString tag = modelKindTag(m);
                if (tag.isEmpty() || kinds.contains(tag)) continue;
                p.why = T("%1 works on %2: '%3' is %4, so it is not an argument of it.")
                            .arg(fnText, kindWords(kinds), m["var"].toString(), kindWords(QStringList{tag}));
                return p;
            }
        }
    }
    QJsonObject last;
    QStringList have;
    int directCount = 0;
    QJsonObject only;
    for (const auto iv : inputs)
    {
        const auto in = iv.toObject();
        if (in["deep"].toBool() || in.contains("keyword")) continue;
        have << in["name"].toString();
        ++directCount;
        only = in;
        const auto s = in["span"].toArray(), l = last["span"].toArray();
        if (last.isEmpty() || s[2].toInt() > l[2].toInt() || (s[2].toInt() == l[2].toInt() && s[3].toInt() > l[3].toInt())) last = in;
    }
    for (const QString& n : names)
    {
        if (have.contains(n))
        {
            // (a model held by a reference only was dealt with above: it is the call's own now)
            p.why = T("'%1' is already one of the models '%2' is given, so dropping it here changes nothing. To change its "
                    "place among them, drop it between two of them.").arg(n, tname);
            return p;
        }
    }
    for (const auto lv : target["lists"].toArray())
    {
        const auto l = lv.toObject();
        QStringList kinds, there;
        for (const auto a : l["accepts"].toArray()) kinds << a.toString();
        for (const auto n : l["names"].toArray()) there << n.toString();
        QStringList only, never;
        for (const auto c : l["only"].toArray()) only << c.toString();
        for (const auto c : l["never"].toArray()) never << c.toString();
        bool fits = true;
        for (const auto& m : models)
        {
            const QString tag = modelKindTag(m), made = m["callee"].toString();
            fits = fits && !there.contains(m["var"].toString()) && (kinds.isEmpty() || tag.isEmpty() || kinds.contains(tag))
                   && (only.isEmpty() || only.contains(made)) && !never.contains(made);
        }
        if (!fits) continue;
        p.ok = true;
        p.after = l["after"].toArray();
        p.text = names.join(", ");
        p.what = T("Use %1 in %2").arg(names.join(", "), tname);
        return p;
    }
    if (target["variadic"].toBool())
    {
        if (last.isEmpty())
        {
            p.why = T("'%1' is made by %2, which takes any number of models, but none is written in its call by "
                    "name, so there is no argument to put %3 after.").arg(tname, fnText, quoted);
            return p;
        }
        p.ok = true;
        p.after = last["span"].toArray();
        p.text = names.join(", ");
        p.what = T("Use %1 in %2").arg(names.join(", "), tname);
        return p;
    }
    if (models.size() > 1)
    {
        p.why = T("'%1' is made by %2, which works on exactly the models it is given and has one place for each, so "
                "several models cannot be dropped on it at once: drop one.").arg(tname, fnText);
        return p;
    }
    if (directCount == 1)
    {
        p.ok = true;
        p.replace = only["span"].toArray();
        p.text = names[0];
        p.what = T("Use %1 in place of %2 in %3").arg(names[0], only["name"].toString(), tname);
        return p;
    }
    p.why = T("'%1' is made by %2, which works on exactly the models it is given%3, so a dropped model could only take the place of one "
              "of them, and nothing says which. Edit the call in the script to swap one.")
                .arg(tname, fnText, have.isEmpty() ? T(" (it uses them inside expressions)") : " (" + have.join(", ") + ")");
    return p;
}

bool ScenePanel::sameKind(const QJsonObject& a, const QJsonObject& b) const
{
    auto kind = [](const QJsonObject& m) {
        const QString type = m["type"].toString();
        return typeClass(type.isEmpty() ? QString("solid") : type);
    };
    if (kind(a) != kind(b)) return false;
    // (a support is not a load: they stand in different lists of a set of conditions)
    return a["condition_role"].toString() == b["condition_role"].toString();
}

ScenePanel::OnPlan ScenePanel::planReplace(const QList<QJsonObject>& models, const QJsonObject& parent, const QString& replaced) const
{
    OnPlan p;
    QStringList names;
    for (const auto& m : models) names << m["var"].toString();
    const QString pname = parent["var"].toString();
    const QJsonObject old = itemBefore(replaced, parent["line"].toInt());
    if (old.isEmpty() || parent["failed"].toBool() || parent["kind"].toString() == "failed")
    {
        p.why = T("'%1' is not a model that can be taken out of its place.").arg(replaced);
        return p;
    }
    for (const auto& m : models)
    {
        const QString name = m["var"].toString();
        if (name == replaced)
        {
            p.why = T("'%1' is the model it would replace, so dropping it here changes nothing.").arg(name);
            return p;
        }
        if (name == pname || dependsOn(m, parent))
        {
            p.why = T("'%1' is made of '%2', so it cannot also be one of its arguments: that would be a loop.").arg(name, pname);
            return p;
        }
        if (!sameKind(m, old))
        {
            p.why = T("'%1' is not the kind of model '%2' is, so it cannot take its place: only a model of the same kind can.")
                        .arg(name, replaced);
            return p;
        }
    }
    // Where the call is given it: the first place it is written
    QJsonObject slot;
    for (const auto iv : parent["inputs"].toArray())
    {
        const auto in = iv.toObject();
        if (in["name"].toString() != replaced) continue;
        if (slot.isEmpty())
        {
            slot = in;
            continue;
        }
        const auto s = in["span"].toArray(), l = slot.value("span").toArray();
        if (s[0].toInt() < l[0].toInt() || (s[0].toInt() == l[0].toInt() && s[1].toInt() < l[1].toInt())) slot = in;
    }
    if (slot.isEmpty())
    {
        p.why = T("'%1' does not say where it uses '%2' (it is used inside an expression), so there is no place to put another.")
                    .arg(pname, replaced);
        return p;
    }
    // (several models take one place only where the call takes several there: a list, or any number of arguments)
    const bool room = slot.value("listed").toBool() || (parent["variadic"].toBool() && !slot.value("deep").toBool() && !slot.contains("keyword"));
    if (models.size() > 1 && !room)
    {
        p.why = T("'%1' is made by %2, which has one place there: drop one model on it to take its place.")
                    .arg(pname, parent["callee"].toString().isEmpty() ? T("its call") : parent["callee"].toString() + "()");
        return p;
    }
    for (const auto iv : parent["inputs"].toArray())
    {
        const auto in = iv.toObject();
        if (names.contains(in["name"].toString()) && in["span"].toArray() != slot.value("span").toArray())
        {
            p.why = T("'%1' is already one of the models '%2' is given, so dropping it here would put it in twice.")
                        .arg(in["name"].toString(), pname);
            return p;
        }
    }
    p.ok = true;
    p.replace = slot.value("span").toArray();
    p.text = names.join(", ");
    p.drop = replaced;
    p.what = T("Use %1 instead of %2 in %3").arg(names.join(", "), replaced, pname);
    return p;
}

static bool listTakes(const QJsonObject& parent, const QJsonObject& m, const QString& relative)
{
    for (const auto lv : parent["lists"].toArray())
    {
        const auto l = lv.toObject();
        QStringList there, kinds;
        for (const auto n : l["names"].toArray()) there << n.toString();
        for (const auto a : l["accepts"].toArray()) kinds << a.toString();
        if (relative.isEmpty() || !there.contains(relative) || there.contains(m["var"].toString())) continue;
        const QString tag = modelKindTag(m);
        if (!kinds.isEmpty() && !tag.isEmpty() && !kinds.contains(tag)) continue;
        return true;
    }
    return false;
}

bool ScenePanel::canDrop(QTreeWidgetItem* over, int at, bool copy, QString* why) const
{
    auto refuse = [&](const QString& text) { if (why) *why = text; return false; };
    if (m_dragResultOn)
    {
        if (!m_source || m_textUnreadable) return false;
        if (!over) return true;
        const QString overType = over->data(COL_NAME, ROLE_TYPE).toString();
        return overType == "item" || overType == "section" || overType == "python" || overType == "dep";
    }
    if (m_dragging && !m_dragPython.isEmpty())
    {
        // A block of plain Python goes above or below a row of the top level (a model, a section's row, another block), never into one: what is inside is locked
        if (!over) return false;
        const QString overType = over->data(COL_NAME, ROLE_TYPE).toString();
        auto parentRow = over->parent();
        // (any row inside a model or a block -- an argument, a name, a statement, a branch -- is locked: said in words, not by the forbidden cursor alone)
        if (parentRow && parentRow->data(COL_NAME, ROLE_TYPE).toString() != "section")
            return refuse(T("Python code is moved among the rows of the top level.  What is inside a model or a block is locked here: edit it in the code editor."));
        if (at == DropOn) return false;
        if (overType != "item" && overType != "section" && overType != "python") return false;
        return !(overType == "python" && over->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt() == m_dragPython["line"].toInt());
    }
    const QList<QJsonObject> models = m_dragging ? m_dragModels : draggedModels();
    if (models.isEmpty()) return false;
    bool anyLocked = false;
    for (const auto& m : models) anyLocked = anyLocked || (!m_dragShadow && m.contains("locked"));
    const QString copyNeedsCall = anyLocked
        ? T("A locked model is read-only, so dragging it never moves it: it makes a reference to it, and a reference only has a place "
            "inside a call. Here there is no call for it to be an argument of: drop it on an operation, or between the models one is made of.")
        : T("A copy is a reference to a model, and a reference only has a place inside a call: here there is no call "
            "for it to be an argument of. Drop it on an operation, or between the models one is made of.");
    if (!over) return at == DropViewport && !copy ? true : (copy ? refuse(copyNeedsCall) : false);
    const QString type = over->data(COL_NAME, ROLE_TYPE).toString();
    if (type == "section")
    {
        // (a model can be dropped above or below the heading of a section -- it stands last in the section above, or first in this one -- never on it)
        if (at == DropOn) return false;
        return copy ? refuse(copyNeedsCall) : true;
    }
    if (type != "item" && type != "dep" && type != "hole" && type != "bcgroup") return false;
    const QJsonObject t = over->data(COL_NAME, ROLE_ITEM).toJsonObject();
    if (type == "bcgroup")
    {
        // dropped on the "boundary conditions" row of a simulation: it is dropped on the simulation (the conditions go in the input of their kind)
        if (at != DropOn) return false;
        const OnPlan plan = planDropOn(models, t);
        return plan.ok ? true : refuse(plan.why);
    }
    if (type == "hole")
    {
        // dropped on a placeholder: it is replaced by the model (nothing is dropped between placeholders)
        if (at != DropOn) return false;
        const OnPlan plan = planFill(models, t, over->data(COL_NAME, ROLE_PART).toInt());
        return plan.ok ? true : refuse(plan.why);
    }
    QJsonObject parent;                         // the statement whose models the row stands among
    if (type == "dep")
    {
        if (at == DropOn)
        {
            const QString shadowName = over->data(COL_NAME, ROLE_PART).toString();
            if (!copy && claimable(models, t)) return true;
            // dropped ON a shadow: a model of its kind takes its place in the call (the reference goes)
            const OnPlan plan = planReplace(models, t, shadowName);
            return plan.ok ? true : refuse(plan.why);
        }
        parent = t;
    }
    else
    {
        for (const auto& m : models)
        {
            if (keyOf(m) == keyOf(t)) return false;
        }
        if (at != DropOn && t.contains("owner")) parent = itemByKey(t["owner"].toString());
    }
    if (at == DropOn)
    {
        if (!copy && claimable(models, t)) return true;
        const bool nests = takesInput(t) || t["hole"].toBool() || (allFields(models) && takesNumber(t)) || (allPoints(models) && takesPoint(t))
                           || regionDrop(t, models);
        QString nestWhy;
        if (nests)
        {
            const OnPlan plan = planDropOn(models, t);
            if (plan.ok) return true;
            nestWhy = plan.why;
        }
        // It cannot go into it.  A model of its kind, dropped on one of the models a call is given, takes its place in that call
        const QJsonObject owner = t.contains("owner") ? itemByKey(t["owner"].toString()) : QJsonObject();
        bool same = true;
        for (const auto& m : models) same = same && sameKind(m, t);
        if (!owner.isEmpty() && same)
        {
            const OnPlan plan = planReplace(models, owner, t["var"].toString());
            return plan.ok ? true : refuse(plan.why);
        }
        if (nests) return refuse(nestWhy);
        return refuse((allFields(models) ? T("'%1' is not made from other models or numbers, so there is nothing for a dropped model to be an argument of.")
                       : allPoints(models) ? T("'%1' is not made from other models or positions, so there is nothing for a dropped model to be an argument of.")
                       : T("'%1' is not made from other models, so there is nothing for a dropped model to be an argument of.")).arg(t["var"].toString()));
    }
    if (parent.isEmpty()) return copy ? refuse(copyNeedsCall) : true;      // (out of every call: a copy needs a call to be in)
    const QStringList have = directInputs(parent);
    const QString pname = parent["var"].toString();
    for (const auto& m : models)
    {
        const QString name = m["var"].toString();
        if (name == pname || dependsOn(m, parent))
            return refuse(T("'%1' is made of '%2', so it cannot also be one of its arguments: that would be a loop.").arg(name, pname));
        if (!have.contains(name) && !parent["variadic"].toBool() && !listTakes(parent, m, t["var"].toString()))
            return refuse(T("'%1' is made by %2, which works on exactly the models it is given (%3), so there is no place between them for another.")
                              .arg(pname, parent["callee"].toString().isEmpty() ? T("its call") : parent["callee"].toString() + "()", have.join(", ")));
        if (copy && have.contains(name))
            return refuse(T("'%1' is already one of the models '%2' is given: a copy would put it in twice, which changes nothing.").arg(name, pname));
    }
    return true;
}

QList<QPair<int, int>> ScenePanel::groupRanges(const QJsonObject& it, bool comments) const
{
    QList<QPair<int, int>> r;
    int a = it["line"].toInt() - 1;
    const int b = it["end_line"].toInt() - 1;
    static const QRegularExpression hidden(R"(^\s*#\s*hidden:)");
    static const QRegularExpression heading(R"(^#\s*(SECTION\b|%%))");
    while (comments && a > 0)
    {
        // (the comment lines right above a definition are about it -- but the heading of a section is about the section: it stays where it is
        // when the first model under it is moved, and a section is started below it)
        const QString t = lineText(a - 1).trimmed();
        if (t.startsWith('#') && !hidden.match(t).hasMatch() && !heading.match(t).hasMatch()) --a;
        else break;
    }
    r << qMakePair(a, b);
    for (const char* key : {"display_line", "hidden_line"})
    {
        if (it.contains(key)) { const int L = it[key].toInt() - 1; r << qMakePair(L, L); }
    }
    for (const char* key : {"gizmo", "handles", "locked", "cache", "cache_off", "custom_resolution"})
    {
        if (it.contains(key))
        {
            const auto o = it[key].toObject();
            r << qMakePair(o["line"].toInt() - 1, o["end_line"].toInt() - 1);
        }
    }
    std::sort(r.begin(), r.end());
    return r;
}

int ScenePanel::groupStart(const QJsonObject& it) const
{
    return groupRanges(it).first().first;
}

int ScenePanel::groupEnd(const QJsonObject& it) const
{
    QSet<int> own;
    for (const auto& r : groupRanges(it))
    {
        for (int l = r.first; l <= r.second; ++l) own.insert(l);
    }
    int e = it["end_line"].toInt();             // (1-based end = the 0-based index of the line after it)
    while (own.contains(e)) ++e;
    return e;
}

bool ScenePanel::moveGroups(QStringList& lines, QVector<int>* origin, const QList<QJsonObject>& models, int at, bool onlyLater,
                            QString* why, QList<QJsonObject>* pulled) const
{
    // What moves: the models asked for, and of what they are made, what is defined from `at` on (it has to be there first)
    QList<QJsonObject> moved;
    QSet<QString> have;
    std::function<void(const QJsonObject&, bool)> add = [&](const QJsonObject& m, bool asked) {
        const QString key = keyOf(m);
        if (have.contains(key)) return;
        if ((!asked || onlyLater) && groupStart(m) < at) return;
        have.insert(key);
        moved << m;
        if (!asked && pulled) *pulled << m;                     // (defined below `at`, and needed by what is moved: it goes along)
        for (const auto d : m["deps"].toArray())
        {
            const QJsonObject dep = itemBefore(d.toString(), m["line"].toInt());
            if (!dep.isEmpty()) add(dep, false);
        }
    };
    for (const auto& m : models) add(m, true);
    if (moved.isEmpty()) return true;
    // A locked model is read-only: no operation moves it, not even to make room for what is made of it -- a reference to it can be made
    // instead (the model tree does that for every drag and every menu)
    for (const auto& m : moved)
    {
        if (!m.contains("locked")) continue;
        if (why) *why = T("%1 is locked: it is read-only, so it is never moved. A reference to it (a shadow) can be put where it is needed.")
                            .arg(m.contains("var") ? m["var"].toString() : m["label"].toString());
        return false;
    }
    std::sort(moved.begin(), moved.end(), [&](const QJsonObject& a, const QJsonObject& b) { return groupStart(a) < groupStart(b); });

    const int n = lines.size();
    at = std::max(0, std::min(at, n));
    QSet<int> gone;
    QStringList block;
    QVector<int> blockOrigin;
    QHash<QString, QString> textOf;             // (the lines of each moved model, as one text)
    for (const auto& m : moved)
    {
        for (const auto& r : groupRanges(m))
        {
            for (int l = r.first; l <= r.second && l < n; ++l)
            {
                if (gone.contains(l)) continue;
                gone.insert(l);
                block << lines[l];
                if (origin) blockOrigin << (*origin)[l];
                textOf[keyOf(m)] += lines[l] + "\n";
            }
        }
    }

    // Nothing may be used before it is defined: not what moves later, and not what moves earlier
    static const QRegularExpression importRe(R"(^\s*(from|import)\s)");
    static const QRegularExpression defineRe(R"(^(?:def|class)\s+(\w+)|^([A-Za-z_][\w\s,]*?)\s*=(?!=))");
    for (const auto& m : moved)
    {
        const int start = groupStart(m);
        if (start < at)
        {
            const QString name = m["var"].toString();
            const QRegularExpression use("\\b" + QRegularExpression::escape(name) + "\\b");
            for (int l = start; l < at && l < n; ++l)
            {
                if (gone.contains(l) || !use.match(lines[l]).hasMatch()) continue;
                if (lines[l].trimmed().startsWith('#')) continue;
                if (why) *why = T("%1 is used on line %2: it cannot be moved below it").arg(name).arg(l + 1);
                return false;
            }
        }
        else
        {
            for (int l = at; l < start && l < n; ++l)
            {
                if (gone.contains(l)) continue;
                if (importRe.match(lines[l]).hasMatch())
                {
                    if (why) *why = T("%1 would come before the import on line %2").arg(m["var"].toString()).arg(l + 1);
                    return false;
                }
                const auto d = defineRe.match(lines[l]);
                if (!d.hasMatch()) continue;
                QStringList names;
                if (!d.captured(1).isEmpty()) names << d.captured(1);
                else for (const QString& s : d.captured(2).split(',')) names << s.trimmed();
                for (const QString& name : names)
                {
                    if (name.isEmpty()) continue;
                    const QRegularExpression use("\\b" + QRegularExpression::escape(name) + "\\b");
                    if (use.match(textOf.value(keyOf(m))).hasMatch())
                    {
                        if (why) *why = T("%1 uses %2, which is defined on line %3: it cannot be moved above it")
                                            .arg(m["var"].toString(), name).arg(l + 1);
                        return false;
                    }
                }
            }
        }
    }

    QStringList out;
    QVector<int> outOrigin;
    for (int i = 0; i <= n; ++i)
    {
        if (i == at)
        {
            out << block;
            outOrigin << blockOrigin;
        }
        if (i < n && !gone.contains(i))
        {
            out << lines[i];
            if (origin) outOrigin << (*origin)[i];
        }
    }
    lines = out;
    if (origin) *origin = outOrigin;
    return true;
}

void ScenePanel::applyLines(const QStringList& before, const QStringList& after, const QString& what,
                            const QVector<int>& origin, const QList<ColShift>& shifts, const QStringList& targets,
                            const QHash<QString, int>& newLength)
{
    // One replacement of what differs (the lines that stay the same at the top and at the bottom are left alone)
    const int n = before.size(), m = after.size();
    int p = 0;
    while (p < n && p < m && before[p] == after[p]) ++p;
    if (p == n && p == m) return;
    int s = 0;
    while (s < n - p && s < m - p && before[n - 1 - s] == after[m - 1 - s]) ++s;
    const int oldEnd = n - s, newEnd = m - s;           // [p, oldEnd) of the old lines is [p, newEnd) of the new ones
    const QString mid = after.mid(p, newEnd - p).join("\n");
    TextEdit e;
    if (oldEnd == p)
    {
        e = p < n ? TextEdit{p, 0, p, 0, mid + "\n"}
                  : TextEdit{n - 1, int(before[n - 1].size()), n - 1, int(before[n - 1].size()), "\n" + mid};
    }
    else if (newEnd == p)
    {
        if (oldEnd < n) e = TextEdit{p, 0, oldEnd, 0, QString()};
        else if (p > 0) e = TextEdit{p - 1, int(before[p - 1].size()), n - 1, int(before[n - 1].size()), QString()};
        else e = TextEdit{0, 0, n - 1, int(before[n - 1].size()), QString()};
    }
    else
    {
        e = TextEdit{p, 0, oldEnd - 1, int(before[oldEnd - 1].size()), mid};
    }
    // The tree this edit gives is worked out first: if it puts a shadow above its original, that is asked ONCE (all of them in
    // one message), before anything is written
    const QJsonObject predicted = predictedScene(n, after, origin, shifts, targets, newLength);
    const QList<Flip> flips = ownershipFlips(predicted);
    const bool go = confirmFlips(flips);
    m_copyAdds.clear();
    if (!go) return;
    m_dropEdited = true;
    emit(editScript(QList<TextEdit>{e}, what));
    // (the tree does not wait for the script to run: it is there at once)
    installPrediction(predicted);
    // (and the viewport's shapes are told which lines went where: see sourceLinesMoved)
    QVector<int> moved(n, -1);
    for (int k = 0; k < origin.size(); ++k)
    {
        if (origin[k] >= 0 && origin[k] < n) moved[origin[k]] = k;
    }
    emit(sourceLinesMoved(moved));
    lightSelected();
}

QJsonObject ScenePanel::predictedScene(int oldCount, const QStringList& after, const QVector<int>& origin, const QList<ColShift>& shifts,
                                       const QStringList& targets, const QHash<QString, int>& newLength, const QString& renameFrom,
                                       const QString& renameTo) const
{
    QVector<int> map(oldCount, -1);
    for (int k = 0; k < origin.size(); ++k)
    {
        if (origin[k] >= 0 && origin[k] < oldCount) map[origin[k]] = k;
    }
    auto newLine = [&](int oldLine1) {              // (1-based; -1: the line is gone)
        if (oldLine1 < 1 || oldLine1 > oldCount) return -1;
        const int k = map[oldLine1 - 1];
        return k < 0 ? -1 : k + 1;
    };
    auto newCol = [&](int oldLine1, int col) {
        int c = col;
        for (const auto& sh : shifts)
        {
            if (sh.line == oldLine1 && col >= sh.col) c += sh.delta;
        }
        return c;
    };

    static const QSet<QString> lineKeys = {"line", "end_line", "display_line", "hidden_line", "part_of"};
    static const QStringList blockKeys = {"gizmo", "handles", "locked", "cache", "cache_off", "custom_resolution"};
    std::function<QJsonValue(const QString&, const QJsonValue&)> walk;
    walk = [&](const QString& key, const QJsonValue& v) -> QJsonValue {
        if (v.isObject())
        {
            const QJsonObject o = v.toObject();
            QJsonObject out;
            for (auto it = o.begin(); it != o.end(); ++it)
            {
                const QString k = it.key();
                if (lineKeys.contains(k) && it.value().isDouble())
                {
                    const int nl = newLine(int(it.value().toDouble()));
                    if (nl > 0) out[k] = nl;            // (a line that is gone leaves its key out)
                    continue;
                }
                const QJsonValue r = walk(k, it.value());
                if (!r.isUndefined()) out[k] = r;
            }
            if (blockKeys.contains(key) && !out.contains("line")) return QJsonValue(QJsonValue::Undefined);
            return out;
        }
        if (v.isArray())
        {
            const QJsonArray a = v.toArray();
            if ((key == "call" || key.endsWith("span")) && a.size() == 4 && a[0].isDouble())
            {
                const int l0 = int(a[0].toDouble()), l1 = int(a[2].toDouble());
                const int n0 = newLine(l0), n1 = newLine(l1);
                if (n0 < 0 || n1 < 0) return a;
                return QJsonArray{n0, newCol(l0, int(a[1].toDouble())), n1, newCol(l1, int(a[3].toDouble()))};
            }
            QJsonArray out;
            for (const auto& e : a)
            {
                const QJsonValue r = walk(key, e);
                if (!r.isUndefined()) out.append(r);
            }
            return out;
        }
        return v;
    };
    QJsonObject scene = walk(QString(), m_scene).toObject();

    // The items, in the order of the script (a statement that was deleted has no line any more: it is gone)
    QList<QJsonObject> list;
    for (const auto v : scene["items"].toArray())
    {
        if (v.toObject().contains("line")) list << v.toObject();
    }
    std::stable_sort(list.begin(), list.end(),
                     [](const QJsonObject& a, const QJsonObject& b) { return a["line"].toInt() < b["line"].toInt(); });

    // A rename: the variable is called something else everywhere
    if (!renameFrom.isEmpty())
    {
        const QRegularExpression keyRe("(:|>)" + QRegularExpression::escape(renameFrom) + "(?=$|#|>)");
        auto renameKey = [&](QString k) { return k.replace(keyRe, "\\1" + renameTo); };
        for (auto& it : list)
        {
            if (it["var"].toString() == renameFrom) it["var"] = renameTo;
            if (it["label"].toString() == renameFrom) it["label"] = renameTo;
            QJsonArray deps;
            for (const auto d : it["deps"].toArray()) deps.append(d.toString() == renameFrom ? renameTo : d.toString());
            it["deps"] = deps;
            QJsonArray inputs;
            for (const auto iv : it["inputs"].toArray())
            {
                auto in = iv.toObject();
                if (in["name"].toString() == renameFrom) in["name"] = renameTo;
                inputs.append(in);
            }
            it["inputs"] = inputs;
            QJsonArray parts;
            for (const auto pv : it["parts"].toArray())
            {
                auto pt = pv.toObject();
                if (pt["var"].toString() == renameFrom) pt["var"] = renameTo;
                parts.append(pt);
            }
            it["parts"] = parts;
            if (it.contains("shadows"))
            {
                QJsonArray marked;
                for (const auto sv : it["shadows"].toArray()) marked.append(sv.toString() == renameFrom ? renameTo : sv.toString());
                it["shadows"] = marked;
            }
            if (it.contains("owner")) it["owner"] = renameKey(it["owner"].toString());
        }
    }

    // The statements that were rewritten use what their new text says
    QSet<QString> vars;
    for (const auto& it : list) if (it.contains("var")) vars.insert(it["var"].toString());
    if (!targets.isEmpty())
    {
        static const QRegularExpression strRe(R"(("""|''')[\s\S]*?\1|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')");
        static const QRegularExpression commentRe(R"(#[^\n]*)");
        static const QRegularExpression nameRe(R"((?<![\w.])([A-Za-z_]\w*)(?!\w)(?!\s*=(?!=)))");
        for (auto& it : list)
        {
            const QString target = it["var"].toString();
            if (!targets.contains(target)) continue;
            if (newLength.contains(target)) it["end_line"] = it["line"].toInt() + newLength.value(target) - 1;
            QString text;
            for (int l = it["line"].toInt(); l <= it["end_line"].toInt(); ++l) text += after.value(l - 1) + "\n";
            {
                // (the `# shadow: a, b` comment: the models this statement holds a reference to without owning them)
                static const QRegularExpression shadowRe(R"(#\s*shadow:\s*([A-Za-z_]\w*(?:\s*,\s*[A-Za-z_]\w*)*))");
                QStringList marked;
                for (auto m = shadowRe.globalMatch(text); m.hasNext();)
                    for (const QString& n : m.next().captured(1).split(",")) marked << n.trimmed();
                if (marked.isEmpty()) it.remove("shadows");
                else it["shadows"] = QJsonArray::fromStringList(marked);
            }
            text.remove(strRe);
            text.remove(commentRe);
            QStringList deps;
            for (auto m = nameRe.globalMatch(text); m.hasNext();)
            {
                const QString name = m.next().captured(1);
                if (name == target || !vars.contains(name) || deps.contains(name)) continue;
                for (const auto& other : list)
                {
                    if (other["var"].toString() == name && other["line"].toInt() < it["line"].toInt()) { deps << name; break; }
                }
            }
            deps.sort();
            it["deps"] = QJsonArray::fromStringList(deps);
            it["stale"] = true;                 // (its inputs and numbers are the run's to say)
        }
    }

    // A model is held by the first statement that uses it when it stands directly above it -- in its section (see outline.py)
    QList<int> sectionLines;
    for (const auto v : scene["sections"].toArray())
    {
        if (v.toObject().contains("line")) sectionLines << v.toObject()["line"].toInt();
    }
    std::sort(sectionLines.begin(), sectionLines.end());
    auto sectionOf = [&](int line) {
        int k = -1;
        for (int i = 0; i < sectionLines.size(); ++i)
        {
            if (sectionLines[i] <= line) k = i;
            else break;
        }
        return k;
    };
    QHash<QString, QList<int>> versions;
    for (int i = 0; i < list.size(); ++i)
    {
        if (list[i].contains("var")) versions[list[i]["var"].toString()] << i;
    }
    // THE NESTING, as outline.py works it out (read the comment there): the rows stand in the order of the script, and a model is the child of its first
    // user only when it stands directly above it -- every row between them is one of that user's own inputs.  Any other row between (another model, a
    // line that makes nothing, a block of plain Python) separates them: the model keeps its row where it is made and the user shows a shadow.  A loop,
    // an if, a with is a user as a statement is (a def or a class is not: it only separates)
    struct NestRow { int line; bool block; int at; };
    QList<QJsonObject> blocks;
    for (const auto v : scene["python"].toArray())
    {
        if (v.toObject().contains("line")) blocks << v.toObject();
    }
    QList<NestRow> nestRows;
    for (int i = 0; i < list.size(); ++i) nestRows << NestRow{list[i]["line"].toInt(), false, i};
    for (int b = 0; b < blocks.size(); ++b) nestRows << NestRow{blocks[b]["line"].toInt(), true, b};
    std::stable_sort(nestRows.begin(), nestRows.end(), [](const NestRow& a, const NestRow& b) { return a.line < b.line; });
    auto nestKey = [&](const NestRow& r) {
        return r.block ? "python@" + QString::number(blocks[r.at]["line"].toInt()) : keyOf(list[r.at]);
    };
    auto nestWants = [&](const NestRow& r) {            // (what a row reads, except what it holds by reference or takes a property of: neither makes the model a child)
        QSet<QString> w;
        if (r.block)
        {
            for (const auto n : blocks[r.at]["reads"].toArray()) w.insert(n.toString());
            return w;
        }
        QStringList marked;
        for (const auto sv : list[r.at]["shadows"].toArray()) marked << sv.toString();
        for (const auto dv : list[r.at]["deps"].toArray())
        {
            if (marked.contains(dv.toString()) || dv.toString() == list[r.at]["attribute_of"].toString()) continue;
            w.insert(dv.toString());
        }
        return w;
    };
    QHash<int, QString> owner;
    for (int index = 0; index < nestRows.size(); ++index)
    {
        QList<NestRow> group{nestRows[index]};
        QSet<QString> groupKeys{nestKey(nestRows[index])};
        for (int j = index - 1; j >= 0; --j)
        {
            const NestRow row = nestRows[j];
            if (row.block || !list[row.at].contains("var")) break;
            if (owner.contains(row.at))
            {
                if (groupKeys.contains(owner[row.at])) continue;        // (an input of an input: it stands in the run, and is held by that input)
                break;
            }
            const QString var = list[row.at]["var"].toString();
            QList<NestRow> members = group;
            std::stable_sort(members.begin(), members.end(), [&](const NestRow& a, const NestRow& b) { return a.line < b.line; });
            int first = -1;
            for (int m = 0; m < members.size() && first < 0; ++m)
            {
                if (!nestWants(members[m]).contains(var)) continue;
                int earlier = -1;
                for (int k : versions.value(var))
                {
                    if (list[k]["line"].toInt() < members[m].line) earlier = k;
                }
                if (earlier == row.at && sectionOf(list[row.at]["line"].toInt()) == sectionOf(members[m].line)) first = m;
            }
            if (first < 0) break;
            owner[row.at] = nestKey(members[first]);
            group << row;
            groupKeys.insert(nestKey(row));
        }
    }
    QJsonArray items;
    for (int i = 0; i < list.size(); ++i)
    {
        QJsonObject it = list[i];
        it.remove("owner");
        if (owner.contains(i)) it["owner"] = owner[i];
        items.append(it);
    }
    scene["items"] = items;
    {
        // (the sections whose heading was moved are where it is now; one whose heading went is gone)
        QList<QJsonObject> sections;
        for (const auto v : scene["sections"].toArray())
        {
            if (v.toObject().contains("line")) sections << v.toObject();
        }
        std::stable_sort(sections.begin(), sections.end(),
                         [](const QJsonObject& a, const QJsonObject& b) { return a["line"].toInt() < b["line"].toInt(); });
        QJsonArray out;
        for (const auto& s : sections) out.append(s);
        scene["sections"] = out;
    }
    return scene;
}

void ScenePanel::installPrediction(const QJsonObject& scene)
{
    m_scene = scene;
    m_predicted = true;
    m_predictedMd5 = m_source ? md5Hex(m_source()) : QString();
    m_predictClock.start();
    rebuild();
    updateMultiNote();
}

void ScenePanel::predictScene(int oldCount, const QStringList& after, const QVector<int>& origin, const QList<ColShift>& shifts,
                              const QStringList& targets, const QHash<QString, int>& newLength, const QString& renameFrom,
                              const QString& renameTo)
{
    const QJsonObject scene = predictedScene(oldCount, after, origin, shifts, targets, newLength, renameFrom, renameTo);
    if (!renameFrom.isEmpty())
    {
        // (what the panel remembers about rows is by their keys: the renamed variable has another one)
        const QRegularExpression keyRe("(:|>)" + QRegularExpression::escape(renameFrom) + "(?=$|#|>)");
        auto renameKey = [&](QString k) { return k.replace(keyRe, "\\1" + renameTo); };
        m_selectedKey = renameKey(m_selectedKey);
        for (auto& k : m_selectOrder) k = renameKey(k);
        // (a name that is being typed in a row: its editor is opened again on the row that has the new key)
        if (auto current = m_tree->currentItem())
            current->setData(COL_NAME, ROLE_KEY, renameKey(current->data(COL_NAME, ROLE_KEY).toString()));
        QHash<QString, bool> expand;
        for (auto it = m_expandState.begin(); it != m_expandState.end(); ++it) expand[renameKey(it.key())] = it.value();
        m_expandState = expand;
    }
    installPrediction(scene);
}

void ScenePanel::movePythonBlock(const QJsonObject& block, QTreeWidgetItem* over, int at)
{
    if (!m_source || !over) return;
    // (the rows must be of the text that is in the editor: the lines come from them)
    const QString current = md5Hex(m_source());
    const bool fresh = m_predicted ? m_predictedMd5 == current : m_scene["source_md5"].toString() == current;
    if (!fresh)
    {
        refuseOutOfDate();
        return;
    }
    const QStringList lines = m_source().split('\n');
    int first = block["line"].toInt() - 1, last = block["end_line"].toInt() - 1;
    if (first < 0 || last >= lines.size() || last < first) return;
    // (the comment lines right above it are about it, and the blank lines under it keep it apart from what follows: both go with it -- but not the heading of a section)
    static const QRegularExpression heading(R"(^#\s*(SECTION\b|%%))");
    static const QRegularExpression hidden(R"(^\s*#\s*hidden:)");
    while (first > 0)
    {
        const QString t = lines[first - 1].trimmed();
        if (t.startsWith('#') && !heading.match(t).hasMatch() && !hidden.match(t).hasMatch()) --first;
        else break;
    }
    while (last + 1 < lines.size() && lines[last + 1].trimmed().isEmpty()) ++last;
    // Where it goes: above the row, or under what the row holds
    const QString type = over->data(COL_NAME, ROLE_TYPE).toString();
    const QJsonObject o = over->data(COL_NAME, ROLE_ITEM).toJsonObject();
    int dest;
    if (at == DropAbove) dest = gapLine(over);
    else if (type == "section") dest = o["line"].toInt();                  // (the line after the heading: first in that section)
    else if (type == "python") dest = o["end_line"].toInt();
    else dest = groupEnd(o);
    dest = std::max(0, std::min(dest, int(lines.size())));
    if (dest >= first && dest <= last + 1) return;                         // (it stays where it is)
    // (a block is written between two statements of the top level, not into a block of code or between the lines of a statement)
    if (!canStartStatementAt(lines, dest))
    {
        notify(T("The block cannot go there: it is inside a block of code."));
        return;
    }
    // (no move may break the script: Python reads the text and says what the move would break -- a name used above the statement that makes it, a function called above its
    // `def` --, and which statements have to go along to keep the script as it is.  One question; the move is then made with them, as one edit)
    QSet<int> gone;
    for (int k = first; k <= last; ++k) gone.insert(k);
    QStringList alongLabels;
    if (m_support)
    {
        QJsonObject request;
        request["source"] = m_source();
        QJsonArray movedRange;
        movedRange.append(first);
        movedRange.append(last);
        QJsonArray movedRanges;
        movedRanges.append(movedRange);
        request["moved"] = movedRanges;
        request["dest"] = dest;
        QString error;
        const QString answer = m_support("move_check", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
        const QJsonObject check = QJsonDocument::fromJson(answer.toUtf8()).object();
        if (check.contains("ok") && !check["ok"].toBool())
        {
            for (const auto l : check["alongLabels"].toArray()) alongLabels << l.toString();
            for (const auto r : check["along"].toArray())
            {
                // (the statement with the comment lines above it and the blank lines under it, as a block goes)
                const auto range = r.toArray();
                int a = range[0].toInt(), b = range[1].toInt();
                while (a > 0)
                {
                    const QString t = lines[a - 1].trimmed();
                    if (t.startsWith('#') && !heading.match(t).hasMatch() && !hidden.match(t).hasMatch() && !gone.contains(a - 1)) --a;
                    else break;
                }
                while (b + 1 < lines.size() && lines[b + 1].trimmed().isEmpty()) ++b;
                for (int k = a; k <= b && k < lines.size(); ++k) gone.insert(k);
            }
            // (the statements it goes with, taken along, make one run that is put down where the place is inside it or right under it -- below the very statement that needs it: that is no
            // move at all, so there is nothing to ask about: it cannot go there)
            const QList<int> run = gone.values();
            const int lo = *std::min_element(run.begin(), run.end()), hi = *std::max_element(run.begin(), run.end());
            if (hi - lo + 1 == run.size() && dest >= lo && dest <= hi + 1)
            {
                notify(T("The block cannot go there: it has to stay in the order of %1.").arg(alongLabels.join(", ")));
                return;
            }
            if (!confirmPythonMove(block["label"].toString(), check, alongLabels)) return;
        }
    }
    QList<int> order = gone.values();
    std::sort(order.begin(), order.end());
    QStringList moved;
    for (int k : order) moved << lines[k];
    QStringList after;
    int above = 0;                                      // (how many of the moved lines were above the place it goes to)
    for (int k = 0; k < lines.size(); ++k)
    {
        if (gone.contains(k)) { if (k < dest) ++above; }
        else after << lines[k];
    }
    const int into = dest - above;
    const bool apart = lines[last].trimmed().isEmpty() || (first > 0 && lines[first - 1].trimmed().isEmpty());
    // (apart from the next statement by a blank line when it stands against it)
    if (apart && into < after.size() && !after[into].trimmed().isEmpty() && !moved.last().trimmed().isEmpty()) moved << QString();
    // (and from what stands above it, when it comes down against that)
    if (apart && into > 0 && !after[into - 1].trimmed().isEmpty() && !moved.first().trimmed().isEmpty()) moved.prepend(QString());
    for (int k = 0; k < moved.size(); ++k) after.insert(into + k, moved[k]);
    // One edit over the lines between the two places (the rest is as it was)
    const int lo = std::min(order.first(), dest), hi = std::max(order.last() + 1, dest);
    const int extra = int(after.size() - lines.size());
    const QStringList region = after.mid(lo, hi - lo + extra);
    emit(editScript(QList<TextEdit>{TextEdit{lo, 0, hi - 1, int(lines[hi - 1].size()), region.join("\n")}},
                    alongLabels.isEmpty() ? T("Move %1").arg(block["label"].toString()) : T("Move %1 with what it needs").arg(block["label"].toString())));
}

bool ScenePanel::confirmPythonMove(const QString& what, const QJsonObject& check, const QStringList& along)
{
    // (a scripted test does not wait for the question, unless it asks for it: FIELDES_SHOW_DIALOGS)
    const bool shown = qEnvironmentVariableIsSet("FIELDES_SHOW_DIALOGS");
    QString list;
    for (const auto v : check["problems"].toArray())
    {
        const QJsonObject p = v.toObject();
        const QString reader = p["reader"].toString(), name = p["name"].toString(), maker = p["maker"].toString();
        const QString line = QString::number(p["line"].toInt());
        list += QString(QChar(0x2022)) + " " + (p["kind"].toString() == "before"
                    ? T("%1 would run before %2 (line %3), which makes %4").arg(reader, maker, line, name)
                    : T("%1 uses %2, which %3 (line %4) makes: that would come below it").arg(reader, name, maker, line)) + "\n";
    }
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION") && !shown)
    {
        fprintf(stderr, "[automation] moving %s would break the script, so %s go along:\n%s", what.toUtf8().constData(),
                along.join(" | ").toUtf8().constData(), list.toUtf8().constData());
        return true;
    }
    QSettings store;
    if (!shown && store.value("hidden-messages/python-move-along", false).toBool()) return true;     // (always the fix)
    QMessageBox box(QMessageBox::Question, T("This would break the script"), T("Moving %1 there would break the script.").arg(what), QMessageBox::NoButton, this);
    box.setObjectName("ConfirmPythonMove");
    QPushButton* fix = box.addButton(along.size() == 1 ? T("Move %1 along").arg(along[0]) : T("Move the %1 statements it goes with along").arg(along.size()),
                                     QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(fix);
    box.setInformativeText(
        list + "\n" +
        T("A line of Python can only use a name that a line above it has made, and a function can only be called below its def: a script that does not keep to that stops with an error.") +
        "\n\n" + T("The easy fix: move the statements it goes with along, in the order they have now:") + "\n" +
        QString(QChar(0x2022)) + " " + along.join("\n" + QString(QChar(0x2022)) + " ") + "\n\n" +
        T("Cancel leaves everything as it is. The whole move is one undo step (Ctrl+Z)."));
    auto again = new QCheckBox(T("Do not show this message again (always move them along)"));
    box.setCheckBox(again);
    box.exec();
    if (box.clickedButton() != fix) return false;
    if (again->isChecked() && !shown) store.setValue("hidden-messages/python-move-along", true);
    return true;
}

void ScenePanel::shiftInsertKey(int lines)
{
    if (m_insertKey.startsWith("python@")) m_insertKey = "python@" + QString::number(m_insertKey.mid(7).toInt() + lines);
}

void ScenePanel::onDrop(QTreeWidgetItem* over, int at, const QPoint& global, bool copy)
{
    if (m_dragResultOn)
    {
        // (an entry of the property drawer of an analysis was dropped: the model is written there)
        const QJsonObject item = m_dragResult;
        const QString property = m_dragResultName;
        m_dragResultOn = false;
        dropResult(item, property, over, at);
        return;
    }
    if (!m_dragPython.isEmpty())
    {
        // (a block of Python was dropped: its lines are moved; nothing else is made of a drop)
        const QJsonObject block = m_dragPython;
        m_dragPython = QJsonObject();
        m_dragModels.clear();
        if (over && at != DropOn) movePythonBlock(block, over, at);
        return;
    }
    // (at once: the mouse was let go, and the script is edited and the tree changed before anything else happens)
    m_dropModels = m_dragModels;
    m_dropShadow = m_dragShadow;
    m_copyAdds.clear();
    m_dragModels.clear();
    finishDrop(over ? over->data(COL_NAME, ROLE_KEY).toString() : QString(), at, global, copy);
}

bool ScenePanel::beginDrag(QTreeWidgetItem* row, QString* text, QIcon* icon, bool ctrl, bool wasSelected)
{
    m_dragSourceLine.clear();
    m_dragShadow = false;
    m_dragPython = QJsonObject();
    QList<QJsonObject> models;
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    if (type == "python")
    {
        // A block of plain Python is carried on its own: it moves among the top-level rows (its lines are moved), nothing else goes with it
        m_dragPython = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        *text = row->text(COL_NAME);
        *icon = row->icon(COL_NAME);
        m_prepareTimer.stop();
        m_dragModels.clear();
        m_dragging = true;
        m_dropEdited = false;
        return true;
    }
    if (type == "dep")
    {
        // A shadow: the reference of a statement to a model that another statement owns.  It is dragged on its own: the
        // reference moves (or, with Ctrl, is copied); the model, and its other references, stay
        const QString name = row->data(COL_NAME, ROLE_PART).toString();
        const QJsonObject stmt = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const QJsonObject ref = itemBefore(name, stmt["line"].toInt());
        if (ref.isEmpty() || !ref.contains("var") || ref["failed"].toBool() || ref["kind"].toString() == "failed") return false;
        models << ref;
        m_dragSourceLine[keyOf(ref)] = stmt["line"].toInt();
        m_dragSourceStmt = stmt;
        m_dragShadow = true;
        *text = name;
        *icon = row->icon(COL_NAME);
    }
    else
    {
        // The models that are dragged: the selected ones (the row pressed is one of them: pressing selected it).  With Ctrl -- a reference -- the row that was
        // pressed is dragged on its own, whatever else was selected: it becomes the selection
        if (ctrl)
        {
            m_tree->setCurrentItem(row, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            const QJsonObject m = modelOfRow(row);
            if (!m.isEmpty()) models << m;
        }
        else
        {
            models = draggedModels();
        }
        Q_UNUSED(wasSelected)
        // (the row of a part of an import stands for the model of that part: its key is the model's, not the row's)
        const QJsonObject own = modelOfRow(row);
        const QString key = !own.isEmpty() ? keyOf(own) : row->data(COL_NAME, ROLE_KEY).toString();
        bool has = false;
        for (const auto& m : models) has = has || keyOf(m) == key;
        if (!has) return false;
        for (const auto& m : models)
        {
            const QJsonObject owner = itemByKey(m["owner"].toString());
            if (!owner.isEmpty()) m_dragSourceLine[keyOf(m)] = owner["line"].toInt();
        }
        *text = models.size() == 1 ? row->text(COL_NAME) : T("%1 models").arg(models.size());
        *icon = row->icon(COL_NAME);
    }
    m_prepareTimer.stop();              // (nothing is written into the script while the models are carried)
    m_dragModels = models;
    m_dragging = true;
    m_dropEdited = false;
    return true;
}

void ScenePanel::onTreeHeld(bool down)
{
    m_treeHeld = down;
    if (down)
    {
        m_prepareTimer.stop();
        return;
    }
    // The button is up.  A drag that did not edit the script, or no drag at all (a click): the selected models are made ready
    // to be dragged, as a selection always does
    if (!m_dropEdited && !selectedModels().isEmpty()) m_prepareTimer.start();
    m_dropEdited = false;
}

////////////////////////////////////////////////////////////////////////////////
// The tree is the structure of the calls

QJsonObject ScenePanel::itemByKey(const QString& key) const
{
    if (key.isEmpty()) return QJsonObject();
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (keyOf(o) == key) return o;
    }
    return QJsonObject();
}

QJsonObject ScenePanel::itemAtLine(int line) const
{
    for (const auto v : m_scene["items"].toArray())
    {
        const auto o = v.toObject();
        if (o["line"].toInt() == line && o.contains("var")) return o;
    }
    return QJsonObject();
}

QJsonObject ScenePanel::sourceStatement(const QJsonObject& m) const
{
    if (m_dragSourceLine.contains(keyOf(m)))
    {
        const int line = m_dragSourceLine.value(keyOf(m));
        const QJsonObject at = itemAtLine(line);
        return at.isEmpty() && m_dragSourceStmt["line"].toInt() == line ? m_dragSourceStmt : at;
    }
    return itemByKey(m["owner"].toString());
}

void ScenePanel::wireRemove(Rewire& w, const QJsonObject& from, const QJsonObject& model) const
{
    const int id = from["line"].toInt();
    const QString name = model["var"].toString();
    const QStringList direct = directInputs(from);
    auto& change = w.edits[id];
    change.item = from;
    if (change.remove.contains(name) || change.hole.contains(name)) return;
    {
        // A model written in a list that the call is given -- loads=[a, b], [push, pull] -- is taken out of the list, and the call keeps
        // the rest: a call does not stop making sense because one of the things in a list is gone.  (A call given one list as an
        // argument cannot do without the last one of it: a placeholder takes its place -- `loads=...` for a list a keyword is given, `[...]` for
        // another -- never an empty list.)
        int seen = 0;
        bool every = true;
        for (const auto iv : from["inputs"].toArray())
        {
            const auto in = iv.toObject();
            if (in["name"].toString() != name) continue;
            ++seen;
            if (!in["listed"].toBool()) every = false;           // (the last one of a list leaves its placeholder: the interpreter says which)
        }
        if (seen > 0 && every)
        {
            change.remove << name;
            return;
        }
    }
    // (a call that takes any number of models keeps as many as its signature cannot do without -- `difference(a, b, *rest)` needs two, so taking
    // one of two out leaves a placeholder -- the function says, so no operation is listed here)
    if (from["variadic"].toBool() && direct.contains(name) &&
        direct.size() - change.remove.size() - 1 >= std::max(1, from["min_inputs"].toInt(1)))
    {
        change.remove << name;
        return;
    }
    // The call cannot do without it (it takes exactly its models, or this is the only one it has, or the model is used inside an
    // expression or a call that is given to it): a placeholder, `...`, takes its place.  The statement stays -- nothing is deleted,
    // nothing is asked -- and the script stops before it until what goes there is written
    change.hole << name;
}

void ScenePanel::wireInsert(Rewire& w, const QJsonObject& parent, const QString& name, const QString& relative,
                            const QString& side) const
{
    auto& change = w.edits[parent["line"].toInt()];
    change.item = parent;
    change.insert << Rewire::Put{name, relative, side};
}

bool ScenePanel::wireStage(const Rewire& w, QStringList& lines, QStringList* targets, QHash<QString, int>* newLength,
                           QString* why) const
{
    // The calls are rewritten by the interpreter (it knows where the commas and brackets are).  The lines stay where they are -- a
    // call that got shorter leaves lines that are marked to go -- so that the line numbers of the scene still say where everything is
    QJsonArray statements;
    for (auto it = w.edits.constBegin(); it != w.edits.constEnd(); ++it)
    {
        const Rewire::Change& c = it.value();
        if (c.remove.isEmpty() && c.insert.isEmpty() && c.hole.isEmpty()) continue;
        QJsonObject o;
        o["var"] = c.item["var"].toString();
        o["line"] = c.item["line"].toInt();
        o["remove"] = QJsonArray::fromStringList(c.remove);
        o["hole"] = QJsonArray::fromStringList(c.hole);
        QJsonArray put;
        for (const auto& p : c.insert)
        {
            QJsonObject q;
            q["name"] = p.name;
            q["relative"] = p.relative;
            q["side"] = p.side;
            put.append(q);
        }
        o["insert"] = put;
        statements.append(o);
    }
    if (!statements.isEmpty())
    {
        if (!m_support || !m_source)
        {
            if (why) *why = T("The interpreter is not ready.");
            return false;
        }
        QJsonObject request;
        request["source"] = m_source();
        request["statements"] = statements;
        QString error;
        const QString answer = m_support("arg_edits", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
        if (answer.isEmpty())
        {
            if (why) *why = error.isEmpty() ? T("Could not change the call.") : error;
            return false;
        }
        const auto out = QJsonDocument::fromJson(answer.toUtf8()).object()["statements"].toArray();
        for (int k = 0; k < out.size() && k < statements.size(); ++k)
        {
            const auto o = out[k].toObject();
            const int a = o["line"].toInt(), b = o["end_line"].toInt();
            const QStringList text = o["text"].toString().split('\n');
            if (a < 0 || b >= lines.size() || b < a) continue;
            for (int i = 0; i <= b - a; ++i) lines[a + i] = i < text.size() ? text[i] : kGone;
            // (a model taken out of the call is not held as a reference by it any more: its `# shadow:` mark goes too)
            for (const char* key : {"remove", "hole"})
                for (const auto nv : statements[k].toObject()[key].toArray())
                    for (int i = 0; i <= b - a; ++i)
                        if (i < text.size()) lines[a + i] = unmarkShadow(lines[a + i], nv.toString());
            const QString var = statements[k].toObject()["var"].toString();
            if (targets) *targets << var;
            if (newLength) (*newLength)[var] = text.size();
        }
    }
    // The numbers written for the surfaces of what was changed, and of what is made of it, do not fit any more
    QList<QJsonObject> changed;
    for (const auto& c : w.edits)
    {
        if (!c.remove.isEmpty() || !c.insert.isEmpty() || !c.hole.isEmpty()) changed << c.item;
    }
    for (const auto v : m_scene["items"].toArray())
    {
        const auto d = v.toObject();
        if (!d.contains("handles") || !d.contains("var")) continue;
        bool hit = false;
        for (const auto& c : changed) hit = hit || d["var"].toString() == c["var"].toString() || dependsOn(d, c);
        if (!hit) continue;
        const auto ex = d["handles"].toObject();
        for (int l = ex["line"].toInt() - 1; l <= ex["end_line"].toInt() - 1; ++l)
            if (l >= 0 && l < lines.size()) lines[l] = kGone;
    }
    return true;
}

void ScenePanel::wireDropGone(QStringList& lines, QVector<int>& origin) const
{
    for (int k = lines.size() - 1; k >= 0; --k)
    {
        if (lines[k] != kGone) continue;
        lines.removeAt(k);
        origin.removeAt(k);
    }
}

bool ScenePanel::isAboveOriginal(const QList<QJsonObject>& models, const QJsonObject& target) const
{
    for (const auto& m : models)
    {
        const QJsonObject owner = itemByKey(m["owner"].toString());
        if (!owner.isEmpty() && owner["line"].toInt() > target["line"].toInt()) return true;
    }
    return false;
}

static QString flipName(const QJsonObject& it)
{
    return "'" + (it.contains("var") ? it["var"].toString() : it["label"].toString()) + "'";
}

QList<ScenePanel::Flip> ScenePanel::ownershipFlips(const QJsonObject& predicted) const
{
    QHash<QString, QJsonObject> oldBy, newBy;
    for (const auto v : m_scene["items"].toArray()) oldBy[keyOf(v.toObject())] = v.toObject();
    for (const auto v : predicted["items"].toArray()) newBy[keyOf(v.toObject())] = v.toObject();
    auto uses = [](const QJsonObject& stmt, const QString& name) {
        for (const auto d : stmt["deps"].toArray()) if (d.toString() == name) return true;
        return false;
    };
    QList<Flip> out;
    for (const auto v : predicted["items"].toArray())
    {
        const QJsonObject it = v.toObject();
        if (!it.contains("var")) continue;
        const QString key = keyOf(it), name = it["var"].toString();
        const QJsonObject before = oldBy.value(key);
        if (before.isEmpty()) continue;
        const QString oldOwner = before["owner"].toString(), newOwner = it["owner"].toString();
        if (oldOwner.isEmpty() || newOwner.isEmpty() || oldOwner == newOwner) continue;
        const QJsonObject original = newBy.value(oldOwner), first = newBy.value(newOwner);
        if (original.isEmpty() || first.isEmpty()) continue;
        if (!uses(original, name)) continue;                    // (it was taken out of the original: nothing is left to be a shadow of)
        // the use that is now first was a use already (a shadow that moved above), or is a reference this drop adds
        const bool was = uses(oldBy.value(newOwner), name);
        const bool added = m_copyAdds.contains(qMakePair(name, first["var"].toString()));
        if (!was && !added) continue;                           // (a model that was moved on purpose to its new place)
        out << Flip{"'" + name + "'", flipName(original), flipName(first), added};
    }
    return out;
}

bool ScenePanel::confirmFlips(const QList<Flip>& flips)
{
    if (flips.isEmpty()) return true;
    // (a scripted test does not wait for the question, unless it asks for it: FIELDES_SHOW_DIALOGS)
    const bool shown = qEnvironmentVariableIsSet("FIELDES_SHOW_DIALOGS");
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION") && !shown)
    {
        for (const auto& f : flips)
            fprintf(stderr, "[automation] a shadow of %s above its original (%s): %s becomes the original\n",
                    f.model.toUtf8().constData(), f.from.toUtf8().constData(), f.to.toUtf8().constData());
        return true;
    }
    QSettings store;
    if (!shown && store.value("hidden-messages/shadow-above-original", false).toBool()) return true;     // (always the fix)
    QString list;
    bool added = false;
    QStringList firsts;
    for (const auto& f : flips)
    {
        list += QString(QChar(0x2022)) + " " + T("%1: %2 would come before %3").arg(f.model, f.to, f.from) + "\n";
        added = added || f.added;
        if (!firsts.contains(f.to)) firsts << f.to;
    }
    const QString lead = flips.size() == 1
        ? T("A shadow of %1 in %2 would come before its original in %3.").arg(flips[0].model, flips[0].to, flips[0].from)
        : T("%1 shadows would come before their originals.").arg(flips.size());
    QMessageBox box(QMessageBox::Question, T("A shadow cannot go above its original"), lead, QMessageBox::NoButton, this);
    box.setObjectName("ConfirmShadow");
    QPushButton* fix = box.addButton(firsts.size() == 1 ? T("Make %1 the original").arg(firsts[0]) : T("Make the first uses the originals"),
                                     QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(fix);
    box.setInformativeText(
        list + "\n" +
        T("A model that stands directly above the first statement that uses it has its row under that statement: that is the original, and every later use is a "
        "shadow. A use that comes first would take that role, so the row would move there and the old place would only show a "
        "shadow: the original cannot stay where it is.") + "\n\n" +
        (added ? T("The easy fix: let the first use be the original place (a model's definition goes directly above it, when nothing in "
                   "between uses it) and leave a reference where the original was now.")
               : T("The easy fix: let the first use be the original place and leave a reference where the original was now.")) +
        "\n\n" + T("Cancel leaves everything as it is. The whole drop is one undo step (Ctrl+Z)."));
    auto again = new QCheckBox(T("Do not show this message again (always make the first use the original)"));
    box.setCheckBox(again);
    box.exec();
    if (box.clickedButton() != fix) return false;
    if (again->isChecked() && !shown) store.setValue("hidden-messages/shadow-above-original", true);
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// Dropping

void ScenePanel::finishDrop(const QString& overKey, int at, const QPoint& global, bool copy)
{
    // The scene is a run behind the text when something was written that was not worked out here (the lines that made a model
    // ready to be dragged): the drop goes ahead when the script has run.  (An edit of a drop is worked out: nothing waits)
    if (m_editPending && m_editClock.elapsed() < 20000)
    {
        m_afterRun = [=] { finishDrop(overKey, at, global, copy); };
        return;
    }
    m_prepareTimer.stop();
    const QList<QJsonObject> models = !m_dropModels.isEmpty() ? m_dropModels : draggedModels();
    static const bool dropTiming = std::getenv("FIELDES_TIMING") != nullptr;
    if (dropTiming) std::fprintf(stderr, "[drop] over '%s' at %d copy %d, %d dragged model(s)\n", overKey.toUtf8().constData(), at, int(copy), int(models.size()));
    if (models.isEmpty()) return;
    QJsonObject target;                     // the model of the row dropped over (for a shadow or a placeholder: the statement it is in)
    QString shadowOf;                       // ... and, for a shadow, the model it stands for
    int holeOf = -1;                        // ... and, for a placeholder, which of the statement's it is
    if (!overKey.isEmpty())
    {
        for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
        {
            const QString type = (*i)->data(COL_NAME, ROLE_TYPE).toString();
            if ((*i)->data(COL_NAME, ROLE_KEY).toString() == overKey && (type == "item" || type == "dep" || type == "hole" || type == "bcgroup" || type == "section"))
            {
                target = (*i)->data(COL_NAME, ROLE_ITEM).toJsonObject();
                if (type == "dep") shadowOf = (*i)->data(COL_NAME, ROLE_PART).toString();
                if (type == "hole") holeOf = (*i)->data(COL_NAME, ROLE_PART).toInt();
                break;
            }
        }
        if (target.isEmpty()) return;
    }
    // Dropped between rows: the call whose models the row stands among, and the model of it that the drop is next to
    QJsonObject parent;
    QString relative;
    if (at != DropOn)
    {
        if (!shadowOf.isEmpty())
        {
            parent = target;
            relative = shadowOf;
        }
        else if (!target.isEmpty() && target.contains("owner"))
        {
            parent = itemByKey(target["owner"].toString());
            relative = target["var"].toString();
        }
    }
    // (the inputs of a rewritten statement are only known once the script has run: what needs them waits for it)
    QList<QJsonObject> involved;
    if (at == DropOn) involved << target;
    involved << parent;
    for (const auto& m : models) involved << sourceStatement(m);
    for (const auto& o : involved)
    {
        if (!o["stale"].toBool()) continue;
        m_afterRun = [=] { finishDrop(overKey, at, global, copy); };
        return;
    }
    // (the script was edited by hand since it ran: the lines the scene names are not those of the text)
    for (const auto& m : models + involved)
    {
        if (m.isEmpty()) continue;
        const QString head = lineText(m["line"].toInt() - 1).trimmed();
        if (!head.startsWith(m["var"].toString()))
        {
            notify(T("The script has changed since it ran: drop again once it has."));
            return;
        }
    }
    if (at == DropOn)
    {
        if (holeOf >= 0)
        {
            // On a placeholder: the model takes its place, at once
            const OnPlan plan = planFill(models, target, holeOf);
            if (!plan.ok)
            {
                notify(plan.why);
                return;
            }
            dropOnModel(models, target, copy, &plan);
            return;
        }
        if (!shadowOf.isEmpty())
        {
            if (!copy && claimIntoCall(models, target)) return;
            // On a shadow: a model of its kind takes its place in the call, and the reference goes
            const OnPlan plan = planReplace(models, target, shadowOf);
            if (!plan.ok)
            {
                notify(plan.why);
                return;
            }
            dropOnModel(models, target, copy, &plan);
            return;
        }
        if (!copy && claimIntoCall(models, target)) return;
        // On a row: what can go into it goes into it; what cannot, and is of the kind of a model a call is given, takes its place
        const bool nests = takesInput(target) || target["hole"].toBool() || (allFields(models) && takesNumber(target))
                           || (allPoints(models) && takesPoint(target)) || regionDrop(target, models);
        if (!nests || !planDropOn(models, target).ok)
        {
            const QJsonObject owner = target.contains("owner") ? itemByKey(target["owner"].toString()) : QJsonObject();
            bool same = true;
            for (const auto& m : models) same = same && sameKind(m, target);
            if (!owner.isEmpty() && same)
            {
                if (owner["stale"].toBool())
                {
                    m_afterRun = [=] { finishDrop(overKey, at, global, copy); };
                    return;
                }
                const OnPlan plan = planReplace(models, owner, target["var"].toString());
                if (!plan.ok)
                {
                    notify(plan.why);
                    return;
                }
                dropOnModel(models, owner, copy, &plan);
                return;
            }
        }
        dropOnModel(models, target, copy);
        return;
    }
    if (!parent.isEmpty())
    {
        insertAmong(models, parent, relative, at == DropBelow, copy);
        return;
    }
    if (copy)
    {
        bool locked = false;
        for (const auto& m : models) locked = locked || (!m_dropShadow && m.contains("locked"));
        notify(locked ? T("A locked model is read-only, so dragging it never moves it: it makes a reference to it, and a reference only has "
                          "a place inside a call. Between top-level rows, or in the empty space, there is no call for it to be an argument "
                          "of: drop it on an operation, or between the models one is made of.")
                      : T("A copy is a reference to a model, and a reference only has a place inside a call. Between top-level rows, or in the "
                          "empty space, there is no call for it to be an argument of: drop it on an operation, or between the models one is made of."));
        return;
    }

    // Between two rows that are no models of a call: the models leave the calls they were in, and stand there in the script
    QStringList names;
    for (const auto& m : models) names << m["var"].toString();
    const QStringList before = (m_source ? m_source() : QString()).split('\n');
    QStringList lines = before;
    QVector<int> origin(lines.size());
    for (int i = 0; i < origin.size(); ++i) origin[i] = i;
    Rewire w;
    QList<QJsonObject> moving;              // (what is dragged out of a call as a shadow is a reference: its model stays where it is)
    for (const auto& m : models)
    {
        const QJsonObject src = sourceStatement(m);
        if (!src.isEmpty()) wireRemove(w, src, m);
        if (!m_dropShadow) moving << m;
    }
    if (moving.isEmpty() && w.edits.isEmpty()) return;
    QString what;
    {
        QStringList from;
        for (const auto& m : models)
        {
            const QJsonObject src = sourceStatement(m);
            if (!src.isEmpty() && !from.contains(src["var"].toString())) from << src["var"].toString();
        }
        what = T("Take %1 out of %2").arg(names.join(", "), from.isEmpty() ? T("its call") : from.join(", "));
    }
    QStringList targets;
    QHash<QString, int> newLength;
    QString why;
    if (!wireStage(w, lines, &targets, &newLength, &why))
    {
        notify(why);
        return;
    }
    // A model that was inside a call and is dragged out to the top level stands there on its own: the other statements that use it hold a
    // reference to it (`# shadow: name`) instead of becoming its owner and taking its row under theirs (the next of them would have it, and the
    // model would still be nested in a call -- only another one)
    if (!m_dropShadow)
    {
        for (const auto& m : moving)
        {
            if (!m.contains("owner") || !m.contains("var")) continue;
            const QString name = m["var"].toString();
            const QString from = sourceStatement(m)["var"].toString();
            for (const auto v : m_scene["items"].toArray())
            {
                const auto u = v.toObject();
                const QString uname = u["var"].toString();
                if (uname.isEmpty() || uname == name || uname == from || !directInputs(u).contains(name)) continue;
                const int last = u["end_line"].toInt() - 1;
                if (last >= 0 && last < lines.size()) lines[last] = markShadow(lines[last], name);
            }
        }
    }
    QList<Dissolve> dissolve;
    if (!moving.isEmpty())
    {
        int place = int(lines.size());
        if (target.contains("marker")) place = at == DropAbove ? target["line"].toInt() - 1 : target["line"].toInt();       // (a section: its heading)
        else if (!target.isEmpty()) place = at == DropAbove ? groupStart(target) : groupEnd(target);
        else while (place > 0 && lines[place - 1].trimmed().isEmpty()) --place;

        // A top-level model that statements hold references to (`# shadow: name`), dragged below the first of them: the reference
        // is the first use then, so the model goes directly above that statement and becomes its own (a message asks first)
        QList<QJsonObject> rest;
        for (const auto& m : moving)
        {
            QJsonObject first;
            if (!m.contains("owner") && m.contains("var"))
            {
                for (const auto v : m_scene["items"].toArray())
                {
                    const auto u = v.toObject();
                    bool marked = false;
                    for (const auto sv : u["shadows"].toArray()) marked = marked || sv.toString() == m["var"].toString();
                    if (!marked || u["line"].toInt() <= m["line"].toInt() || groupStart(u) >= place) continue;
                    if (first.isEmpty() || u["line"].toInt() < first["line"].toInt()) first = u;
                }
            }
            if (first.isEmpty())
            {
                rest << m;
                continue;
            }
            for (int l = first["line"].toInt() - 1; l <= first["end_line"].toInt() - 1 && l < lines.size(); ++l)
                lines[l] = unmarkShadow(lines[l], m["var"].toString());
            QString ignored;
            if (!moveGroups(lines, &origin, {m}, groupStart(first), false, &ignored))
            {
                notify(ignored);
                return;
            }
            dissolve << Dissolve{m, first};
        }
        // A statement dragged above a top-level model it only references: the model is needed by it, so its definition goes along
        // (directly above the statement) -- and then the reference is the first use, the same
        QList<QJsonObject> pulled;
        {
            QStringList probe = lines;
            QVector<int> probeOrigin = origin;
            QString ignored;
            if (!rest.isEmpty() && moveGroups(probe, &probeOrigin, rest, place, false, &ignored, &pulled))
            {
                for (const auto& p : pulled)
                {
                    if (p.contains("owner") || !p.contains("var")) continue;
                    for (const auto& u : rest + pulled)
                    {
                        bool marked = false;
                        for (const auto sv : u["shadows"].toArray()) marked = marked || sv.toString() == p["var"].toString();
                        if (!marked || u["line"].toInt() <= p["line"].toInt()) continue;
                        for (int l = u["line"].toInt() - 1; l <= u["end_line"].toInt() - 1 && l < lines.size(); ++l)
                            lines[l] = unmarkShadow(lines[l], p["var"].toString());
                        dissolve << Dissolve{p, u};
                        break;
                    }
                }
            }
        }
        if (!rest.isEmpty())
        {
            // What was taken out of a call is out of it, whatever its new place: a place that would put its definition below a statement
            // that uses it (or that the script cannot have it at) leaves the model where its definition is and the call a placeholder.
            // Only a plain move, with nothing taken out of a call, is refused
            QStringList moved = lines;
            QVector<int> movedOrigin = origin;
            if (moveGroups(moved, &movedOrigin, rest, place, false, &why))
            {
                lines = moved;
                origin = movedOrigin;
            }
            else if (w.edits.isEmpty())
            {
                notify(why);
                return;
            }
        }
        if (!dissolve.isEmpty() && !confirmDissolve(dissolve)) return;
        for (const auto& d : dissolve)
            if (!targets.contains(d.user["var"].toString())) targets << d.user["var"].toString();
    }
    wireDropGone(lines, origin);
    const bool left = !w.edits.isEmpty();
    applyLines(before, lines, left ? what : "Move " + names.join(", "), origin, QList<ColShift>(), targets, newLength);
    m_prepareAgain = true;              // (what is selected is made ready to be dragged, once the script has run)
}

bool ScenePanel::confirmDissolve(const QList<Dissolve>& list)
{
    if (list.isEmpty()) return true;
    // (a scripted test does not wait for the question, unless it asks for it: FIELDES_SHOW_DIALOGS)
    const bool shown = qEnvironmentVariableIsSet("FIELDES_SHOW_DIALOGS");
    auto name = [](const QJsonObject& it) { return "'" + (it.contains("var") ? it["var"].toString() : it["label"].toString()) + "'"; };
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION") && !shown)
    {
        for (const auto& d : list)
            fprintf(stderr, "[automation] %s would be above %s, which it holds a reference to: %s becomes part of it\n",
                    name(d.user).toUtf8().constData(), name(d.model).toUtf8().constData(), name(d.model).toUtf8().constData());
        return true;
    }
    QSettings store;
    if (!shown && store.value("hidden-messages/shadow-top-level", false).toBool()) return true;      // (always the fix)
    QString items;
    QStringList users;
    for (const auto& d : list)
    {
        items += QString(QChar(0x2022)) + " " + T("%1 would be above %2, which it only references").arg(name(d.user), name(d.model)) + "\n";
        if (!users.contains(name(d.user))) users << name(d.user);
    }
    const QString lead = list.size() == 1
        ? T("%1 would come before %2, which it holds a reference to.").arg(name(list[0].user), name(list[0].model))
        : T("%1 statements would come before models they hold references to.").arg(list.size());
    QMessageBox box(QMessageBox::Question, T("A shadow cannot stand alone in the tree"), lead, QMessageBox::NoButton, this);
    box.setObjectName("ConfirmShadow");
    QPushButton* fix = box.addButton(list.size() == 1 ? T("Make %1 part of %2").arg(name(list[0].model), name(list[0].user))
                                                      : T("Make them part of the statements above them"),
                                     QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(fix);
    box.setInformativeText(
        items + "\n" +
        T("A model that stands directly above the first statement that uses it has its real row under that statement, and a reference to it is a shadow. A shadow can only be an "
        "argument of a statement: it never stands by itself in the tree. The model keeps its own row at the top level only while the "
        "statements that use it merely hold a reference (their line says '# shadow: name'). Once such a statement is above it, that "
        "use comes first, so the one inside the statement is the real model.") + "\n\n" +
        T("The easy fix: the model's definition goes directly above that statement and becomes the statement's own, and the separate "
        "row at the top level is gone (a statement that uses it too keeps a shadow of it).") + "\n\n" +
        T("Cancel leaves everything as it is. The whole drop is one undo step (Ctrl+Z)."));
    auto again = new QCheckBox(T("Do not show this message again (always do this)"));
    box.setCheckBox(again);
    box.exec();
    if (box.clickedButton() != fix) return false;
    if (again->isChecked() && !shown) store.setValue("hidden-messages/shadow-top-level", true);
    return true;
}

void ScenePanel::markShadows(QStringList& lines, const QList<QJsonObject>& models, const QJsonObject& target, int last, bool copy,
                             bool reference) const
{
    // A reference to a model that nothing else uses is MARKED in the call's statement (`# shadow: e`): its first use would make the
    // statement the owner and move the model's row under it, and a Ctrl+drag leaves the model where it is. A model that is moved
    // into the call for good (a plain drag) is the call's own, so it is not marked there, and a reference to it that was dragged
    // from another call is not marked in that one any more
    const int first = target["line"].toInt() - 1;
    for (const auto& m : models)
    {
        const QString name = m["var"].toString();
        for (int l = first; l <= last && l < lines.size(); ++l) lines[l] = unmarkShadow(lines[l], name);
        if (!copy)
        {
            const QJsonObject src = sourceStatement(m);
            if (!src.isEmpty())
                for (int l = src["line"].toInt() - 1; l <= src["end_line"].toInt() - 1 && l < lines.size(); ++l)
                    lines[l] = unmarkShadow(lines[l], name);
        }
        if (reference && !m.contains("owner") && last >= 0 && last < lines.size()) lines[last] = markShadow(lines[last], name);
    }
}

void ScenePanel::insertAmong(const QList<QJsonObject>& models, const QJsonObject& parent, const QString& relative, bool after,
                             bool copy)
{
    const QString pname = parent["var"].toString();
    QStringList names;
    for (const auto& m : models) names << m["var"].toString();
    if (names.contains(relative))
    {
        if (models.size() > 1)
            notify(T("The models were dropped next to one of themselves, so there is no place to put them: drop them next to a model "
                   "that is not among the dragged ones."));
        return;                             // (dropped next to itself: nothing changes)
    }
    const QStringList have = directInputs(parent);
    Rewire w;
    QStringList moved;
    for (const auto& m : models)
    {
        const QString name = m["var"].toString();
        if (name == pname || dependsOn(m, parent))
        {
            notify(T("%1 is made of %2, directly or through other models, so it cannot also be one of its arguments: "
                   "that would be a loop (%2 needs %1 to be built, and %1 would need %2).").arg(name, pname));
            return;
        }
        const bool already = have.contains(name);
        const QJsonObject src = sourceStatement(m);
        const bool fromHere = !src.isEmpty() && src["line"].toInt() == parent["line"].toInt();
        if (copy && already)
        {
            notify(T("%1 is already one of the models %2 is given: a copy would put the same model in twice, which "
                   "changes nothing.").arg(name, pname));
            return;
        }
        if (already && !fromHere)
        {
            notify(T("%1 is already one of the models %2 is given (it stands under it in the tree), so dragging it from "
                   "elsewhere would give it twice. Drag the one that stands under %2 to move it.").arg(name, pname));
            return;
        }
        if (!already && !parent["variadic"].toBool() && !listTakes(parent, m, relative))
        {
            notify(T("%1 works on exactly the models it is given (%2), so there is no place between them "
                   "for another: a new model has to take the place of one. Drop %3 on %1 to choose which one, "
                   "or drop one of its own models here to reorder them.").arg(pname, have.join(", "), name));
            return;
        }
        if (!copy)
        {
            if (fromHere)
            {
                // (moved within the call: out of its old place, into the new one)
                auto& change = w.edits[parent["line"].toInt()];
                change.item = parent;
                change.remove << name;
            }
            else if (!src.isEmpty())
            {
                wireRemove(w, src, m);
            }
        }
        wireInsert(w, parent, name, relative, after ? "after" : "before");
        moved << name;
    }
    const QStringList before = (m_source ? m_source() : QString()).split('\n');
    QStringList lines = before;
    QVector<int> origin(lines.size());
    for (int i = 0; i < origin.size(); ++i) origin[i] = i;
    const QString what = (copy ? T("Use %1 in %2") : T("Move %1 in %2")).arg(names.join(", "), pname);
    bool above = false;
    if (copy || m_dropShadow)
    {
        // (the references this drop adds: whether one is above the original is asked once, when the tree it gives is known)
        above = isAboveOriginal(models, parent);
        for (const auto& m : models) m_copyAdds << qMakePair(m["var"].toString(), pname);
    }
    QStringList targets;
    QHash<QString, int> newLength;
    QString why;
    if (!wireStage(w, lines, &targets, &newLength, &why))
    {
        notify(why);
        return;
    }
    {
        const int len = newLength.contains(pname) ? newLength.value(pname) : parent["end_line"].toInt() - parent["line"].toInt() + 1;
        markShadows(lines, models, parent, parent["line"].toInt() - 1 + len - 1, copy, copy || m_dropShadow);
    }
    // (what is defined below the call moves up, with what it is made of: it has to be there first)
    bool placed = false;
    if (above)
    {
        // the fix: the model is now the original of this call, and its definition goes directly above it when nothing in between
        // uses it (if something does, it stays where it is, which is above the call already)
        QStringList tidied = lines;
        QVector<int> tidiedOrigin = origin;
        QString ignored;
        if (moveGroups(tidied, &tidiedOrigin, models, groupStart(parent), false, &ignored))
        {
            lines = tidied;
            origin = tidiedOrigin;
            placed = true;
        }
    }
    if (!placed && !moveGroups(lines, &origin, models, groupStart(parent), true, &why))
    {
        notify(why);
        return;
    }
    wireDropGone(lines, origin);
    applyLines(before, lines, what, origin, QList<ColShift>(), targets, newLength);
    m_prepareAgain = true;
}

bool ScenePanel::claimable(const QList<QJsonObject>& models, const QJsonObject& target) const
{
    if (target["var"].toString().isEmpty() || target["failed"].toBool() || models.isEmpty() || !m_source) return false;
    const QString targetKey = keyOf(target);
    const QStringList direct = directInputs(target);
    bool any = false;
    for (const auto& m : models)
    {
        const QString name = m["var"].toString();
        if (name.isEmpty() || !direct.contains(name)) return false;
        if (m["owner"].toString() != targetKey) any = true;
    }
    return any;
}

bool ScenePanel::claimIntoCall(const QList<QJsonObject>& models, const QJsonObject& target)
{
    static const bool timing = std::getenv("FIELDES_TIMING") != nullptr;
    const QString tname = target["var"].toString();
    if (tname.isEmpty() || target["failed"].toBool() || models.isEmpty() || !m_source)
    {
        if (timing) std::fprintf(stderr, "[claim] not made: target '%s' failed %d models %d source %d\n", tname.toUtf8().constData(), int(target["failed"].toBool()), int(models.size()), int(bool(m_source)));
        return false;
    }
    const QString targetKey = keyOf(target);
    const QStringList direct = directInputs(target);
    if (timing) std::fprintf(stderr, "[claim] target '%s' key '%s' has %d direct inputs, %d dragged models\n", tname.toUtf8().constData(), targetKey.toUtf8().constData(), int(direct.size()), int(models.size()));
    QList<QJsonObject> claimed;
    QSet<QString> names;
    for (const auto& m : models)
    {
        const QString name = m["var"].toString();
        if (timing) std::fprintf(stderr, "[claim]   dragged '%s' owner '%s' direct %d\n", name.toUtf8().constData(), m["owner"].toString().toUtf8().constData(), int(direct.contains(name)));
        if (name.isEmpty() || !direct.contains(name)) return false;             // (not an input of the call: the other rules decide)
        if (m["owner"].toString() == targetKey) continue;                       // (its row stands under the call already)
        claimed << m;
        names << name;
    }
    if (claimed.isEmpty()) return false;                                        // (they all stand under it: "changes nothing" is true, and the other rules say it)
    // What is made of them and is an input of the call too moves with them: it has to stay below what it is made of
    bool grew = true;
    while (grew)
    {
        grew = false;
        for (const QString& name : direct)
        {
            if (names.contains(name)) continue;
            const QJsonObject in = itemBefore(name, target["line"].toInt());
            if (in.isEmpty() || in["owner"].toString() == targetKey) continue;
            for (const auto d : in["deps"].toArray())
            {
                if (!names.contains(d.toString())) continue;
                claimed << in;
                names << name;
                grew = true;
                break;
            }
        }
    }
    const QStringList before = m_source().split('\n');
    QStringList lines = before;
    QVector<int> origin(lines.size());
    for (int i = 0; i < origin.size(); ++i) origin[i] = i;
    // (a reference the call held to one of them, `# shadow: name`, goes: it is the call's own now)
    for (const auto& m : claimed)
        for (int l = target["line"].toInt() - 1; l <= target["end_line"].toInt() - 1 && l < lines.size(); ++l)
            lines[l] = unmarkShadow(lines[l], m["var"].toString());
    QString why;
    if (!moveGroups(lines, &origin, claimed, groupStart(target), false, &why))
    {
        if (timing) std::fprintf(stderr, "[claim] the statements cannot be moved: %s\n", why.toUtf8().constData());
        notify(why);
        return true;
    }
    if (timing) std::fprintf(stderr, "[claim] moved %d model(s) above '%s'; the text %s\n", int(claimed.size()), tname.toUtf8().constData(), lines == before ? "is the same" : "changed");
    QStringList listed;
    for (const auto& m : claimed) listed << m["var"].toString();
    const QString what = listed.size() <= 3 ? T("Make %1 part of %2").arg(listed.join(", "), tname)
                                            : T("Make %1 and %2 more part of %3").arg(listed.mid(0, 2).join(", ")).arg(listed.size() - 2).arg(tname);
    applyLines(before, lines, what, origin, QList<ColShift>(), QStringList{tname}, QHash<QString, int>());
    m_prepareAgain = true;
    return true;
}

void ScenePanel::dropOnModel(const QList<QJsonObject>& models, const QJsonObject& target, bool copy, const OnPlan* given)
{
    QStringList names;
    for (const auto& m : models) names << m["var"].toString();
    const QString tname = target["var"].toString();

    // Writes the models' names into the target's call -- in place of an input, or after the last one -- and makes sure they are
    // defined before it (what is below it moves up, with what it is made of): one edit of the script.  A model that was an input of
    // another call is taken out of that one (unless this is a copy)
    const OnPlan plan0 = given ? *given : planDropOn(models, target);
    if (plan0.ok && plan0.own && !copy)
    {
        // (the call held them by reference, `# shadow: name`: the mark goes, and the first user that is not a reference owns them)
        const QStringList before = (m_source ? m_source() : QString()).split('\n');
        QStringList lines = before;
        QVector<int> origin(lines.size());
        for (int i = 0; i < origin.size(); ++i) origin[i] = i;
        for (const auto& m : models)
            for (int l = target["line"].toInt() - 1; l <= target["end_line"].toInt() - 1 && l < lines.size(); ++l)
                lines[l] = unmarkShadow(lines[l], m["var"].toString());
        applyLines(before, lines, plan0.what, origin, QList<ColShift>(), QStringList{tname}, QHash<QString, int>());
        m_prepareAgain = true;
        return;
    }
    if (plan0.ok && plan0.own && copy)
    {
        notify((names.size() > 1 ? T("%1 are already referenced by %2 (a shadow of it is there), so a copy changes nothing. Drag it without Ctrl to make it %2's own: its row moves in.")
                                 : T("%1 is already referenced by %2 (a shadow of it is there), so a copy changes nothing. Drag it without Ctrl to make it %2's own: its row moves in."))
                   .arg(names.join(", "), tname));
        return;
    }
    const auto run = [=](const QJsonArray& replace, const QJsonArray& after, const QString& text, bool above) {
        const OnPlan& plan = plan0;
        Rewire w;
        QStringList from;
        if (!copy)
        {
            for (const auto& m : models)
            {
                const QJsonObject src = sourceStatement(m);
                if (src.isEmpty() || src["line"].toInt() == target["line"].toInt()) continue;
                wireRemove(w, src, m);
                if (!from.contains(src["var"].toString())) from << src["var"].toString();
            }
        }
        const QStringList before = (m_source ? m_source() : QString()).split('\n');
        QStringList lines = before;
        QVector<int> origin(lines.size());
        for (int i = 0; i < origin.size(); ++i) origin[i] = i;
        // (the place the models are written into: one, or several when the drop goes to several inputs of the call -- the last place of the
        // text first, so that the places before it stay where they are)
        struct Write { QJsonArray span; bool replaces; QString text; };
        QList<Write> writes;
        writes << Write{replace.isEmpty() ? after : replace, !replace.isEmpty(), text};
        for (const auto& pc : plan.more) writes << Write{pc.replace.isEmpty() ? pc.after : pc.replace, !pc.replace.isEmpty(), pc.text};
        std::sort(writes.begin(), writes.end(), [](const Write& a, const Write& b) {
            const int al = a.span.size() == 4 ? a.span[2].toInt() : 0, bl = b.span.size() == 4 ? b.span[2].toInt() : 0;
            return al != bl ? al > bl : (a.span.size() == 4 ? a.span[3].toInt() : 0) > (b.span.size() == 4 ? b.span[3].toInt() : 0);
        });
        QList<ColShift> shifts;
        for (const Write& w : writes)
        {
            const int l0 = w.span.size() == 4 ? w.span[0].toInt() - 1 : -1;
            if (l0 < 0 || l0 >= lines.size() || w.span[2].toInt() - 1 != l0)
            {
                notify(T("Could not find where %1 takes its models.").arg(tname));
                return;
            }
            const int c0 = w.span[1].toInt(), c1 = w.span[3].toInt();
            if (!w.replaces)
            {
                lines[l0].insert(c1, ", " + w.text);
                shifts << ColShift{l0 + 1, c1, int(w.text.size()) + 2};
            }
            else
            {
                lines[l0].replace(c0, c1 - c0, w.text);
                shifts << ColShift{l0 + 1, c1, int(w.text.size()) - (c1 - c0)};
            }
        }
        if (!plan.drop.isEmpty())
        {
            // (a model that was replaced is not used by the call any more: if the call held it by reference, the mark goes too)
            QString text;
            for (int l = target["line"].toInt() - 1; l <= target["end_line"].toInt() - 1 && l < lines.size(); ++l) text += lines[l] + "\n";
            text.remove(shadowComment());
            if (!QRegularExpression("\\b" + QRegularExpression::escape(plan.drop) + "\\b").match(text).hasMatch())
                for (int l = target["line"].toInt() - 1; l <= target["end_line"].toInt() - 1 && l < lines.size(); ++l)
                    lines[l] = unmarkShadow(lines[l], plan.drop);
        }
        // The numbers of the target, and of what is made of it, are not what they were: a handles() line written for them
        // does not fit any more (the lines are marked, and go once the models have been moved)
        for (const auto v : m_scene["items"].toArray())
        {
            const auto d = v.toObject();
            if (!d.contains("handles") || !d.contains("var")) continue;
            if (d["var"].toString() != tname && !dependsOn(d, target)) continue;
            const auto ex = d["handles"].toObject();
            for (int l = ex["line"].toInt() - 1; l <= ex["end_line"].toInt() - 1; ++l)
                if (l >= 0 && l < lines.size()) lines[l] = kGone;
        }
        QStringList targets{tname};
        QHash<QString, int> newLength;
        QString why;
        if (!wireStage(w, lines, &targets, &newLength, &why))
        {
            notify(why);
            return;
        }
        markShadows(lines, models, target, target["end_line"].toInt() - 1, copy, (copy || m_dropShadow) && !allFields(models) && !allPoints(models));
        bool placed = false;
        if (above)
        {
            // the fix: the model is now the original of this call, and its definition goes directly above it when nothing in between
            // uses it (if something does, it stays where it is, which is above the call already)
            QStringList tidied = lines;
            QVector<int> tidiedOrigin = origin;
            QString ignored;
            if (moveGroups(tidied, &tidiedOrigin, models, groupStart(target), false, &ignored))
            {
                lines = tidied;
                origin = tidiedOrigin;
                placed = true;
            }
        }
        if (!placed && !moveGroups(lines, &origin, models, groupStart(target), true, &why))
        {
            notify(why);
            return;
        }
        wireDropGone(lines, origin);
        applyLines(before, lines, plan.what.isEmpty() ? (copy ? T("Use %1 in %2") : T("Move %1 in %2")).arg(names.join(", "), tname) : plan.what,
                   origin, shifts, targets, newLength);
        m_prepareAgain = true;
    };

    // (no question about what goes where: the plan is what the rules say, or the reason it cannot be done; the one question there
    // is, is a reference that would go above the original)
    if (!plan0.ok)
    {
        notify(plan0.why);
        return;
    }
    bool above = false;
    if ((copy || m_dropShadow) && !allFields(models) && !allPoints(models))
    {
        above = isAboveOriginal(models, target);
        for (const auto& m : models) m_copyAdds << qMakePair(m["var"].toString(), tname);
    }
    run(plan0.replace, plan0.after, plan0.text, above);
}


////////////////////////////////////////////////////////////////////////////////
// Renaming a variable

bool ScenePanel::applyRename(const QString& oldName, const QString& newText, bool live)
{
    const QString newName = newText.trimmed();
    if (newName == oldName) return true;
    if (newName.isEmpty() || !m_support || !m_source) return false;
    QJsonObject request;
    request["source"] = m_source();
    request["old"] = oldName;
    request["new"] = newName;
    QString error;
    const QString answer = m_support("rename_edits", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)),
                                     &error);
    if (answer.isEmpty())
    {
        if (!live) notify(error.isEmpty() ? T("Could not rename %1.").arg(oldName) : error);
        return false;
    }
    const auto edits = QJsonDocument::fromJson(answer.toUtf8()).object()["edits"].toArray();
    if (edits.isEmpty())
    {
        if (!live) notify(T("%1 is not used in the script.").arg(oldName));
        return false;
    }
    QList<TextEdit> out;
    QList<ColShift> shifts;
    const int delta = int(newName.size() - oldName.size());
    for (const auto ev : edits)
    {
        const auto e = ev.toArray();                            // [line (0-based), first column, end column]
        out << TextEdit{e[0].toInt(), e[1].toInt(), e[0].toInt(), e[2].toInt(), newName};
        shifts << ColShift{e[0].toInt() + 1, e[2].toInt(), delta};
    }
    if (live) emit(editScriptLive(out, "Rename " + oldName + " to " + newName));
    else emit(editScript(out, "Rename " + oldName + " to " + newName));
    // (at once)
    const int n = (m_source ? m_source() : QString()).split('\n').size();
    QVector<int> origin(n);
    for (int i = 0; i < n; ++i) origin[i] = i;
    predictScene(n, QStringList(), origin, shifts, QStringList(), QHash<QString, int>(), oldName, newName);
    return true;
}

void ScenePanel::liveRename(QTreeWidgetItem* row, const QString& typed)
{
    const QString name = row->data(COL_NAME, ROLE_RENAME).toString();           // (what the script calls it now)
    if (!(m_renaming.active && m_renaming.current == name)) m_renaming = Renaming{name, name, true};
    if (applyRename(name, typed, true)) m_renaming.current = typed.trimmed();
}

void ScenePanel::endRenaming(bool keep)
{
    const Renaming r = m_renaming;
    m_renaming = Renaming();
    // (Escape: the name it had when the typing began)
    if (!keep) m_revertClock.start();
    if (!keep && r.active && r.current != r.original) applyRename(r.current, r.original, true);
}

bool ScenePanel::staleWhileRenaming(const QJsonObject& scene) const
{
    // (only while the name is being typed: a name editor that is gone -- it lost the keyboard, the tree was cleared -- holds nothing back)
    if (!m_renaming.active || !static_cast<SceneTree*>(m_tree)->isEditing()) return false;
    for (const auto v : scene["items"].toArray())
        if (v.toObject()["var"].toString() == m_renaming.current) return false;
    return true;
}

////////////////////////////////////////////////////////////////////////////////
// What the guided tour and the tests need

QWidget* ScenePanel::treeViewport() const
{
    return m_tree->viewport();
}

int ScenePanel::treeScroll() const
{
    return m_tree->verticalScrollBar()->value();
}

bool ScenePanel::isShadow(QTreeWidgetItem* row) const
{
    return row && row->data(COL_NAME, ROLE_TYPE).toString() == "dep";
}

QTreeWidgetItem* ScenePanel::rowUnder(const QString& parentVar, const QString& modelVar) const
{
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* r = *i;
        QTreeWidgetItem* p = r->parent();
        if (!p || p->data(COL_NAME, ROLE_ITEM).toJsonObject()["var"].toString() != parentVar) continue;
        const QString type = r->data(COL_NAME, ROLE_TYPE).toString();
        if (type == "hole" && (modelVar == "placeholder" || r->text(COL_NAME) == modelVar)) return r;    // (the first placeholder of the statement, or the one for that input)
        if (type == "bcgroup" && modelVar == "boundary conditions") return r;      // (the conditions row of the simulation)
        if (type != "dep" && type != "item") continue;
        const QString name = type == "dep" ? r->data(COL_NAME, ROLE_PART).toString()
                                           : r->data(COL_NAME, ROLE_ITEM).toJsonObject()["var"].toString();
        if (name == modelVar) return r;
    }
    return nullptr;
}

QRect ScenePanel::rowRect(const QString& prefix, QWidget* in)
{
    QTreeWidgetItem* row = nullptr;
    for (auto r : m_tree->findItems(prefix, Qt::MatchStartsWith | Qt::MatchRecursive, 0))
    {
        if (!isShadow(r)) { row = r; break; }           // (a shadow is the reference to a model, not the model)
    }
    if (!row) return QRect();
    expandTo(row);
    m_tree->scrollToItem(row);
    const QRect r = m_tree->visualItemRect(row);
    if (r.isEmpty()) return QRect();
    const QRect full(0, r.top(), m_tree->viewport()->width(), r.height());
    return QRect(m_tree->viewport()->mapTo(in, full.topLeft()), full.size());
}

void ScenePanel::setRowOpen(const QString& prefix, bool open)
{
    for (auto r : m_tree->findItems(prefix, Qt::MatchStartsWith | Qt::MatchRecursive, 0))
    {
        if (isShadow(r) || r->childCount() == 0) continue;
        if (open) expandTo(r);
        r->setExpanded(open);
        return;
    }
}

bool ScenePanel::rowIsOpen(const QString& prefix) const
{
    for (auto r : m_tree->findItems(prefix, Qt::MatchStartsWith | Qt::MatchRecursive, 0))
    {
        if (isShadow(r)) continue;
        return r->childCount() == 0 || r->isExpanded();
    }
    return false;
}

bool ScenePanel::sectionClosed() const
{
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        if ((*i)->data(COL_NAME, ROLE_TYPE).toString() == "section" && (*i)->childCount() > 0 && !(*i)->isExpanded()) return true;
    }
    return false;
}

void ScenePanel::setSectionsOpen(bool open)
{
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        if ((*i)->data(COL_NAME, ROLE_TYPE).toString() == "section" && (*i)->childCount() > 0) (*i)->setExpanded(open);
    }
}

QPoint ScenePanel::sectionArrowPoint(QWidget* in)
{
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* r = *i;
        if (r->data(COL_NAME, ROLE_TYPE).toString() != "section" || r->childCount() == 0) continue;
        m_tree->scrollToItem(r);
        const QRect rect = m_tree->visualItemRect(r);
        return m_tree->viewport()->mapTo(in, QPoint(m_tree->indentation() / 2 + 1, rect.center().y()));
    }
    return QPoint();
}

bool ScenePanel::isNaming() const
{
    return m_startSectionRename >= 0 || static_cast<SceneTree*>(m_tree)->isEditing();
}

void ScenePanel::showSettings(bool open)
{
    for (int k = 0; k < m_tree->topLevelItemCount(); ++k)
    {
        auto r = m_tree->topLevelItem(k);
        if (r->data(COL_NAME, ROLE_TYPE).toString() == "settings") r->setExpanded(open);
    }
}

bool ScenePanel::settingsOpen() const
{
    for (int k = 0; k < m_tree->topLevelItemCount(); ++k)
    {
        auto r = m_tree->topLevelItem(k);
        if (r->data(COL_NAME, ROLE_TYPE).toString() == "settings") return r->isExpanded();
    }
    return false;
}

////////////////////////////////////////////////////////////////////////////////
// The render settings, edited in the tree

void ScenePanel::insertSettingLine(const QString& call, const QString& fn, bool live)
{
    // After the last of the render settings the script has, else after the last import, else at the top
    const QStringList lines = (m_source ? m_source() : QString()).split('\n');
    int after = -1;
    const auto settings = m_scene["settings"].toObject();
    for (const QString fn : {"set_bounds", "set_resolution", "set_quality"})
    {
        if (settings.contains(fn) && settings[fn].toObject().contains("end_line"))
            after = std::max(after, settings[fn].toObject()["end_line"].toInt() - 1);
    }
    if (after < 0)
    {
        for (int i = 0; i < lines.size(); ++i)
        {
            if (lines[i].startsWith("import ") || lines[i].startsWith("from ")) after = i;
        }
    }
    const QString what = "Set " + call.section('(', 0, 0);
    QList<TextEdit> edit;
    int line0 = 0;
    if (after >= 0)
    {
        const int len = int(lines[after].size());
        edit << TextEdit{after, len, after, len, "\n" + call};
        line0 = after + 1;
    }
    else
    {
        edit << TextEdit{0, 0, 0, 0, call + "\n"};
    }
    if (live) emit(editScriptLive(edit, what));
    else emit(editScript(edit, what));
    if (!fn.isEmpty()) m_liveSettings[fn] = LiveSetting{line0, 0, call};      // (the next key rewrites this line)
    m_liveSettingStale = true;
    m_editPending = true;               // (a line was added: the scene's lines are a run behind)
    m_editClock.start();
}

////////////////////////////////////////////////////////////////////////////////
// What is collapsed (kept for the file, tied to the code editor's folds), and the sections

namespace {

// Where the collapse of a file's rows is kept: under the editor's key for the file
QString expandStorageKey(const QString& file)
{
    return "tree-state/" + md5Hex(file);
}

}   // anonymous namespace

QString ScenePanel::sectionKey(int index) const
{
    const QJsonArray sections = m_scene["sections"].toArray();
    if (index < 0 || index >= sections.size()) return QString();
    const QString name = sections[index].toObject()["name"].toString();
    int n = 0;
    for (int i = 0; i < index; ++i)
    {
        if (sections[i].toObject()["name"].toString() == name) ++n;
    }
    return "section:" + name + "#" + QString::number(n);
}

int ScenePanel::foldLineOf(QTreeWidgetItem* row) const
{
    const QString type = row->data(COL_NAME, ROLE_TYPE).toString();
    if (type != "item" && type != "section") return -1;
    return row->data(COL_NAME, ROLE_ITEM).toJsonObject()["line"].toInt() - 1;
}

bool ScenePanel::holdsPlaceholder(QTreeWidgetItem* row) const
{
    for (int k = 0; k < row->childCount(); ++k)
    {
        auto c = row->child(k);
        if (c->data(COL_NAME, ROLE_TYPE).toString() == "hole" || holdsPlaceholder(c)) return true;
    }
    return false;
}

void ScenePanel::noteExpansion(QTreeWidgetItem* row, bool open)
{
    const QString key = row->data(COL_NAME, ROLE_KEY).toString();
    // A row that holds a placeholder is not closed: that is where the user has to write
    if (!open && !m_foldSyncing && holdsPlaceholder(row))
    {
        QTimer::singleShot(0, this, [this, key] {
            for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
            {
                if ((*i)->data(COL_NAME, ROLE_KEY).toString() == key) { (*i)->setExpanded(true); break; }
            }
        });
        return;
    }
    m_expandState[key] = open;
    m_expandSaveTimer.start();
    // The lines of the statement or the section fold in the code editor with its row
    if (m_foldSyncing) return;
    const int line = foldLineOf(row);
    if (line < 0) return;
    m_foldSyncing = true;
    emit(foldRequested(line, !open));
    m_foldSyncing = false;
    if (open && row->data(COL_NAME, ROLE_TYPE).toString() == "section") refoldInside(row);
}

void ScenePanel::refoldInside(QTreeWidgetItem* row)
{
    // (opening a section shows all of its lines again, the lines of the statements that are closed in it too: they are folded again)
    std::function<void(QTreeWidgetItem*)> walk = [&](QTreeWidgetItem* r) {
        for (int k = 0; k < r->childCount(); ++k)
        {
            auto c = r->child(k);
            const int line = foldLineOf(c);
            const QString key = c->data(COL_NAME, ROLE_KEY).toString();
            if (line >= 0 && c->childCount() > 0 && m_expandState.contains(key) && !m_expandState.value(key) && !holdsPlaceholder(c))
            {
                m_foldSyncing = true;
                emit(foldRequested(line, true));
                m_foldSyncing = false;
            }
            walk(c);
        }
    };
    walk(row);
}

void ScenePanel::editorFolded(int line0, bool folded)
{
    if (m_foldSyncing || m_rebuilding) return;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        if (row->childCount() == 0 || foldLineOf(row) != line0) continue;
        if (folded && holdsPlaceholder(row))
        {
            // (a placeholder is not hidden: the lines open again)
            m_foldSyncing = true;
            emit(foldRequested(line0, false));
            m_foldSyncing = false;
            return;
        }
        m_expandState[row->data(COL_NAME, ROLE_KEY).toString()] = !folded;
        m_expandSaveTimer.start();
        m_foldSyncing = true;
        row->setExpanded(!folded);
        m_foldSyncing = false;
        if (!folded && row->data(COL_NAME, ROLE_TYPE).toString() == "section") refoldInside(row);
        return;
    }
}

bool ScenePanel::textMatchesScene() const
{
    // (a tree of an older text has other lines than the text that is in the editor now)
    return m_source && m_scene["source_md5"].toString() == md5Hex(m_source());
}

void ScenePanel::applyFolds()
{
    // The code editor's folds are set to the rows of the tree, with every tree: the lines of a statement or of a section are folded where its row is
    // closed and shown where it is open.  A model that is new, or whose file was just opened, has no choice of the user's: its row is closed (open
    // where a placeholder is in it, or the user is writing), and so are its lines -- the tree and the code are one state, whichever of them was
    // changed
    if (m_scene["items"].toArray().isEmpty() && m_scene["sections"].toArray().isEmpty()) return;
    if (!textMatchesScene()) return;
    QSet<int> done;                 // (a line is set by its first row: the outermost)
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        if (row->childCount() == 0) continue;
        const int line = foldLineOf(row);
        if (line < 0 || done.contains(line)) continue;
        done.insert(line);
        m_foldSyncing = true;
        emit(foldRequested(line, !row->isExpanded()));
        m_foldSyncing = false;
    }
}

void ScenePanel::loadExpandState()
{
    m_expandState.clear();
    const QString file = m_fileKey ? m_fileKey() : QString();
    if (file.isEmpty()) return;
    QSettings settings;
    const QJsonObject o = QJsonDocument::fromJson(settings.value(expandStorageKey(file)).toString().toUtf8()).object();
    for (const auto v : o["open"].toArray()) m_expandState[v.toString()] = true;
    for (const auto v : o["closed"].toArray()) m_expandState[v.toString()] = false;
}

void ScenePanel::saveExpandState()
{
    const QString file = m_fileKey ? m_fileKey() : QString();
    if (file.isEmpty()) return;
    QSettings settings;
    const QString key = expandStorageKey(file);
    if (m_expandState.isEmpty())
    {
        if (settings.contains(key)) settings.remove(key);
        return;
    }
    QJsonArray open, closed;
    int count = 0;
    for (auto it = m_expandState.begin(); it != m_expandState.end() && count < 3000; ++it, ++count)
        (it.value() ? open : closed).append(it.key());
    QJsonObject o;
    o["path"] = file;
    o["open"] = open;
    o["closed"] = closed;
    o["saved"] = double(QDateTime::currentSecsSinceEpoch());
    const bool isNew = !settings.contains(key);
    settings.setValue(key, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
    if (!isNew) return;
    // (only so many files are remembered: the ones not touched for longest go)
    settings.beginGroup("tree-state");
    const QStringList keys = settings.childKeys();
    const int keep = 300;
    if (keys.size() > keep)
    {
        QList<QPair<qint64, QString>> ages;
        for (const QString& k : keys)
            ages << qMakePair(qint64(QJsonDocument::fromJson(settings.value(k).toString().toUtf8()).object().value("saved").toDouble()), k);
        std::sort(ages.begin(), ages.end());
        for (int i = 0; i < keys.size() - keep; ++i) settings.remove(ages[i].second);
    }
    settings.endGroup();
}

void ScenePanel::createSectionBefore(QTreeWidgetItem* below)
{
    if (!m_source) return;
    // (the rows must be of the text that is in the editor: the line the section is written on comes from them)
    const QString current = md5Hex(m_source());
    const bool fresh = m_predicted ? m_predictedMd5 == current : m_scene["source_md5"].toString() == current;
    if (!fresh)
    {
        refuseOutOfDate();
        return;
    }
    const QStringList lines = m_source().split('\n');
    int at = gapLine(below);
    at = std::max(0, std::min(at, int(lines.size())));
    QSet<QString> names;
    for (const auto v : m_scene["sections"].toArray()) names << v.toObject()["name"].toString();
    int n = int(names.size()) + 1;
    QString name;
    do { name = T("Section %1").arg(n++); } while (names.contains(name));
    QString text = "# SECTION " + name + "\n";
    int header = at;
    if (at > 0 && !lines.value(at - 1).trimmed().isEmpty())
    {
        text = "\n" + text;
        header = at + 1;
    }
    m_startSectionRename = header;          // (typed in as soon as the row of the new section is there)
    m_startSectionTries = 0;
    // (followed by the tree at once: the lines of the rows -- and of the shapes in the viewport -- move down with the heading)
    editFollowed(QList<TextEdit>{TextEdit{at, 0, at, 0, text}}, "Add section " + name, [](QJsonObject&, const QVector<int>&) {});
}

void ScenePanel::createSectionAtEnd()
{
    if (!m_source) return;
    const QString current = md5Hex(m_source());
    const bool fresh = m_predicted ? m_predictedMd5 == current : m_scene["source_md5"].toString() == current;
    if (!fresh)
    {
        refuseOutOfDate();
        return;
    }
    const QStringList lines = m_source().split('\n');
    QSet<QString> names;
    for (const auto v : m_scene["sections"].toArray()) names << v.toObject()["name"].toString();
    int n = int(names.size()) + 1;
    QString name;
    do { name = T("Section %1").arg(n++); } while (names.contains(name));
    // After the last line that has something on it: a blank line, and the heading (what is typed under it is in the section)
    int last = int(lines.size()) - 1;
    while (last >= 0 && lines[last].trimmed().isEmpty()) --last;
    TextEdit edit;
    int header;
    if (last < 0)
    {
        edit = TextEdit{0, 0, 0, 0, "# SECTION " + name + "\n"};
        header = 0;
    }
    else if (last + 1 < lines.size())
    {
        edit = TextEdit{last + 1, 0, last + 1, 0, "\n# SECTION " + name + "\n"};
        header = last + 2;
    }
    else
    {
        edit = TextEdit{last, int(lines[last].size()), last, int(lines[last].size()), "\n\n# SECTION " + name + "\n"};
        header = last + 2;
    }
    m_startSectionRename = header;          // (typed in as soon as the row of the new section is there)
    m_startSectionTries = 0;
    editFollowed(QList<TextEdit>{edit}, "Add section " + name, [](QJsonObject&, const QVector<int>&) {});
}

int ScenePanel::gapLine(QTreeWidgetItem* below) const
{
    const QJsonObject it = below->data(COL_NAME, ROLE_ITEM).toJsonObject();
    // (a section's heading and a block of Python start where the text says; a model's row starts above what it is made of)
    const bool sectionRow = below->data(COL_NAME, ROLE_TYPE).toString() == "section" || below->data(COL_NAME, ROLE_TYPE).toString() == "python";
    int at = sectionRow ? it["line"].toInt() - 1 : groupStart(it);
    if (!sectionRow)
    {
        // (the models a row holds are defined above it: the gap starts above them too)
        std::function<void(QTreeWidgetItem*)> earliest = [&](QTreeWidgetItem* r) {
            for (int k = 0; k < r->childCount(); ++k)
            {
                auto c = r->child(k);
                if (c->data(COL_NAME, ROLE_TYPE).toString() != "item") continue;
                at = std::min(at, groupStart(c->data(COL_NAME, ROLE_ITEM).toJsonObject()));
                earliest(c);
            }
        };
        earliest(below);
    }
    return std::max(0, at);
}

QString ScenePanel::gapKey(QTreeWidgetItem* row) const
{
    if (row->data(COL_NAME, ROLE_TYPE).toString() == "section")
        return "section:" + row->data(COL_NAME, ROLE_ITEM).toJsonObject()["name"].toString();
    return row->data(COL_NAME, ROLE_KEY).toString();
}

QTreeWidgetItem* ScenePanel::insertionRow(bool* end, bool* active) const
{
    *end = true;
    *active = m_insertSet;
    if (!m_insertSet || m_insertKey.isEmpty() || !m_source || m_textUnreadable) return nullptr;
    auto tree = static_cast<SceneTree*>(m_tree);
    if (!tree->gapAbove) return nullptr;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        if (!tree->gapAbove(row)) continue;
        if (gapKey(row) == m_insertKey)
        {
            *end = false;
            return row;
        }
    }
    return nullptr;             // (the row it was above is gone: the point is at the end)
}

int ScenePanel::insertionLine(const QStringList& lines) const
{
    bool end = true, active = false;
    QTreeWidgetItem* row = insertionRow(&end, &active);
    if (!row || end || !m_source) return -1;
    // (the rows must be of the text that is in the editor: the line comes from them)
    const QString current = md5Hex(m_source());
    const bool fresh = m_predicted ? m_predictedMd5 == current : m_scene["source_md5"].toString() == current;
    if (!fresh) return -1;
    const int at = gapLine(row);
    if (at >= lines.size()) return -1;
    // (a statement cannot be written inside a block of code, or between the lines of another statement)
    if (!canStartStatementAt(lines, at)) return -1;
    return at;
}

void ScenePanel::placeInsertion(const QString& key, bool atEnd)
{
    if (!m_source) return;
    m_insertSet = true;
    m_insertKey = key;
    int line = 0;
    if (!atEnd)
    {
        bool end = true, active = false;
        QTreeWidgetItem* row = insertionRow(&end, &active);
        if (row) line = gapLine(row);
        else atEnd = true;
    }
    m_tree->viewport()->update();
    emit(insertionChosen(line, atEnd));
}

void ScenePanel::setEditorCursor(int line0, int col0)
{
    if (!m_source || m_textUnreadable || m_dragging) return;
    // (the rows must be of the text the cursor is in)
    const QString current = md5Hex(m_source());
    const bool fresh = m_predicted ? m_predictedMd5 == current : m_scene["source_md5"].toString() == current;
    if (!fresh) return;
    auto tree = static_cast<SceneTree*>(m_tree);
    if (!tree->gapAbove) return;
    struct Gap { int at, stop; QString key; };
    QList<Gap> gaps;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        if (!tree->gapAbove(row)) continue;
        const QString rowType = row->data(COL_NAME, ROLE_TYPE).toString();
        const QJsonObject rowItem = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
        const int at = gapLine(row);
        // (a section is its heading: what is written under it belongs to the rows below; a block of Python is its own lines)
        gaps.append(Gap{at, rowType == "section" ? at + 1 : rowType == "python" ? rowItem["end_line"].toInt() : groupEnd(rowItem), gapKey(row)});
    }
    // Inside a statement -- anywhere but the first column of its first line -- the point is after it; on that column it is before it; between statements it is above the next one
    int from = line0;
    for (const Gap& g : gaps)
        if (line0 >= g.at && line0 < g.stop && !(line0 == g.at && col0 == 0)) from = std::max(from, g.stop);
    QString key;
    int best = std::numeric_limits<int>::max();
    for (const Gap& g : gaps)
    {
        if (g.at >= from && g.at < best)
        {
            best = g.at;
            key = g.key;
        }
    }
    if (m_insertSet && key == m_insertKey) return;
    m_insertSet = true;
    m_insertKey = key;
    m_tree->viewport()->update();
}

void ScenePanel::openProperties(QTreeWidgetItem* row, const QPoint& global)
{
    const QJsonObject it = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    const QJsonArray props = it["properties"].toArray();
    if (props.isEmpty()) return;
    if (m_drawer) m_drawer->close();
    const QString var = it["var"].toString();
    // The drawer: opens at the side of the tab, lists what the model has -- its fields first, then its numbers -- and a click on one writes it as a
    // model of its own, under the statement
    auto drawer = new QFrame(this, Qt::Popup);
    m_drawer = drawer;
    drawer->setObjectName("PropertyDrawer");
    drawer->setAttribute(Qt::WA_DeleteOnClose);
    drawer->setStyleSheet(
        "#PropertyDrawer { background: rgb(16, 56, 72); border: 1px solid rgba(42, 161, 152, 190); border-radius: 9px; }"
        "QLabel { color: #93a1a1; font-size: 8pt; padding: 0px; background: transparent; }"
        "QLabel#DrawerTitle { color: #eee8d5; font-weight: bold; font-size: 10pt; }"
        "QLabel#DrawerSub { color: #2aa198; font-size: 8pt; font-weight: bold; }"
        "QFrame#DrawerRule { background: rgba(147, 161, 161, 70); border: none; max-height: 1px; min-height: 1px; }"
        "QPushButton[propertyRow=\"true\"] { background: transparent; border: none; border-radius: 5px; text-align: left; padding: 0px; }"
        "QPushButton[propertyRow=\"true\"]:hover { background: rgba(38, 139, 210, 170); }");
    auto outer = new QVBoxLayout(drawer);
    outer->setContentsMargins(10, 9, 10, 9);
    outer->setSpacing(5);
    // The head: the model, and what this is
    {
        auto head = new QHBoxLayout;
        head->setSpacing(7);
        auto icon = new QLabel;
        icon->setPixmap(TypeIcons::icon(it["type"].toString("simulation"), false, it["domain"].toString()).pixmap(16, 16));
        auto title = new QLabel(var);
        title->setObjectName("DrawerTitle");
        auto sub = new QLabel(T("PROPERTIES"));
        sub->setObjectName("DrawerSub");
        head->addWidget(icon);
        head->addWidget(title);
        head->addStretch(1);
        head->addWidget(sub);
        outer->addLayout(head);
        auto rule = new QFrame;
        rule->setObjectName("DrawerRule");
        outer->addWidget(rule);
    }
    auto holder = new QWidget;
    holder->setStyleSheet("background: transparent;");
    auto lay = new QVBoxLayout(holder);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(1);
    QString lastKind;
    int rows = 0, groups = 0;
    for (const auto pv : props)
    {
        const QJsonObject p = pv.toObject();
        const QString name = p["name"].toString();
        const QString kind = p["kind"].toString();
        const QString group = kind == "field" ? T("FIELDS") : T("NUMBERS");
        if (group != lastKind)
        {
            lastKind = group;
            auto g = new QLabel(group);
            g->setStyleSheet("color: #2aa198; font-size: 7.5pt; font-weight: bold; padding: 7px 0px 2px 3px;");
            lay->addWidget(g);
            ++groups;
        }
        auto b = new QPushButton;
        b->setObjectName("prop_" + name);
        b->setProperty("propertyRow", true);
        b->setFixedHeight(24);
        b->setCursor(Qt::PointingHandCursor);
        b->setToolTip(kind == "field"
            ? T("A field of %1: `%2_1 = %1.%2` is written below it, a model like any other (shown in the field viewer, sliced, used in other models)").arg(var, name)
            : T("A number of %1: `%2_1 = %1.%2` is written below it").arg(var, name));
        auto row2 = new QHBoxLayout(b);
        row2->setContentsMargins(7, 0, 8, 0);
        row2->setSpacing(7);
        auto glyph = new QLabel;
        glyph->setAttribute(Qt::WA_TransparentForMouseEvents);
        glyph->setFixedWidth(16);
        glyph->setAlignment(Qt::AlignCenter);
        glyph->setPixmap(TypeIcons::icon("result", false, it["domain"].toString()).pixmap(14, 14));
        row2->addWidget(glyph);
        auto nameLabel = new QLabel(name);
        nameLabel->setStyleSheet("color: #eee8d5; font-size: 9pt; background: transparent;");
        nameLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        row2->addWidget(nameLabel);
        row2->addStretch(1);
        if (!p["text"].toString().isEmpty())
        {
            auto value = new QLabel(p["text"].toString());
            value->setStyleSheet("color: #b4c0c0; font-size: 8.5pt; font-family: Consolas, monospace; background: transparent;");
            value->setAttribute(Qt::WA_TransparentForMouseEvents);
            row2->addSpacing(16);
            row2->addWidget(value);
        }
        connect(b, &QPushButton::clicked, this, [this, it, name, drawer] {
            drawer->close();
            addProperty(it, name);
        });
        {
            auto* dragger = new ResultDragFilter(b);
            dragger->begin = [this, it, name](const QPoint& g) { beginResultDrag(it, name, g); };
            dragger->move = [this](const QPoint& g) { moveResultDrag(g); };
            dragger->end = [this, drawer](const QPoint& g) { finishResultDrag(g); drawer->close(); };
            b->installEventFilter(dragger);
        }
        lay->addWidget(b);
        ++rows;
    }
    auto scroll = new QScrollArea;
    scroll->setWidget(holder);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("QScrollArea { background: transparent; } QScrollBar:vertical { width: 8px; background: transparent; }"
                          "QScrollBar::handle:vertical { background: rgba(147, 161, 161, 120); border-radius: 3px; }"
                          "QScrollBar::add-line, QScrollBar::sub-line { height: 0px; }");
    scroll->setMinimumWidth(270);
    scroll->setFixedHeight(std::min(rows * 25 + groups * 24 + 4, 470));
    outer->addWidget(scroll);
    // (what the result found, written as text: the key numbers a result card shows)
    QStringList exports;
    for (const auto ev : it["exports"].toArray()) exports << ev.toString();
    {
        auto rule = new QFrame;
        rule->setObjectName("DrawerRule");
        outer->addWidget(rule);
        auto hint = new QLabel(T("Click one: it is written below %1 as a model of its own.").arg(var));
        hint->setWordWrap(true);
        hint->setMaximumWidth(270);
        outer->addWidget(hint);
    }
    if (exports.contains("summary"))
    {
        auto save = new QPushButton(T("Export the key numbers as text..."));
        save->setObjectName("exportKeyNumbers");
        save->setCursor(Qt::PointingHandCursor);
        save->setStyleSheet("QPushButton { color: #eee8d5; background: rgba(147, 161, 161, 36); border: 1px solid rgba(147, 161, 161, 100);"
                            " border-radius: 5px; padding: 4px 9px; font-size: 8.5pt; text-align: left; }"
                            "QPushButton:hover { background: rgba(38, 139, 210, 170); border-color: rgba(38, 139, 210, 220); }");
        connect(save, &QPushButton::clicked, this, [this, var, drawer] {
            drawer->close();
            emit(exportRequested(var, "results", ".txt"));
        });
        outer->addWidget(save);
    }
    drawer->adjustSize();
    // (it opens at the right of the tab, level with it: a drawer that comes out of the panel, not a menu on top of the rows)
    QPoint at = mapToGlobal(QPoint(width() + 30, 0));
    if (m_propTab && m_propTab->isVisible()) at = m_propTab->mapToGlobal(QPoint(m_propTab->width() + 6, -2));
    else at.setY(global.y());
    if (auto screen = QGuiApplication::screenAt(global))
    {
        const QRect avail = screen->availableGeometry();
        at.setX(std::min(at.x(), avail.right() - drawer->width()));
        at.setY(std::max(avail.top(), std::min(at.y(), avail.bottom() - drawer->height())));
    }
    drawer->move(at);
    if (auto tab = static_cast<PropertyTab*>(m_propTab.data())) { tab->active = true; tab->update(); }
    connect(drawer, &QObject::destroyed, this, [this] {
        if (auto tab = static_cast<PropertyTab*>(m_propTab.data())) { tab->active = false; tab->update(); }
        m_propTabHide.start();
    });
    drawer->show();
}

// The tab that opens the drawer: it sticks out of the right edge of the panel, level with the hovered row of a model that has properties
void ScenePanel::showPropertyTab(QTreeWidgetItem* row)
{
    if (!parentWidget() || !row) return;
    m_propTabHide.stop();
    m_propTabKey = row->data(COL_NAME, ROLE_KEY).toString();
    if (!m_propTab)
    {
        auto tab = new PropertyTab(parentWidget());
        tab->clicked = [this] {
            if (!m_propTab) return;
            QTreeWidgetItem* r = nullptr;
            for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
                if ((*i)->data(COL_NAME, ROLE_KEY).toString() == m_propTabKey) { r = *i; break; }
            if (r) openProperties(r, m_propTab->mapToGlobal(QPoint(m_propTab->width(), 0)));
        };
        tab->entered = [this] { m_propTabHide.stop(); };
        tab->left = [this] { m_propTabHide.start(); };
        m_propTab = tab;
    }
    placePropertyTab();
}

void ScenePanel::placePropertyTab()
{
    if (!m_propTab || !parentWidget()) return;
    if (m_propTab->parentWidget() != parentWidget()) m_propTab->setParent(parentWidget());
    QTreeWidgetItem* row = nullptr;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
        if ((*i)->data(COL_NAME, ROLE_KEY).toString() == m_propTabKey) { row = *i; break; }
    if (!row || !isVisible()) { hidePropertyTab(); return; }
    const QRect r = m_tree->visualItemRect(row);
    if (r.isEmpty() || r.bottom() < 0 || r.top() > m_tree->viewport()->height()) { hidePropertyTab(); return; }
    const QPoint top = m_tree->viewport()->mapTo(parentWidget(), QPoint(0, r.top()));
    const QString var = row->data(COL_NAME, ROLE_ITEM).toJsonObject()["var"].toString();
    m_propTab->setToolTip(T("Properties of %1: its fields and numbers").arg(var));
    // (in the viewport the tab sticks out of the panel's right edge; in a window of its own the panel fills the window, and the tab stands inside its edge)
    const int tabX = property("floating").toBool() ? geometry().right() - 19 : geometry().right() - 1;
    m_propTab->setGeometry(tabX, top.y() - 1, 20, std::max(22, r.height() + 2));
    m_propTab->show();
    m_propTab->raise();
}

void ScenePanel::hidePropertyTab()
{
    if (m_propTab && m_propTab->isVisible() && !m_drawer) m_propTab->hide();
}

void ScenePanel::applyPropertyGutter()
{
    QMargins m = contentsMargins();
    const int gutter = property("floating").toBool() ? 20 : 0;
    if (m.right() == gutter) return;
    m.setRight(gutter);
    setContentsMargins(m);
    if (m_propTab && m_propTab->isVisible()) placePropertyTab();
}

QPoint ScenePanel::propertyArrowPoint(const QString& prefix, QWidget* in)
{
    const QRect r = propertyTabRect(prefix, in);
    return r.isEmpty() ? QPoint() : r.center();
}

QRect ScenePanel::propertyTabRect(const QString& prefix, QWidget* in)
{
    for (auto r : m_tree->findItems(prefix, Qt::MatchStartsWith | Qt::MatchRecursive, 0))
    {
        if (isShadow(r)) continue;
        expandTo(r);
        m_tree->scrollToItem(r);
        const QRect rect = m_tree->visualItemRect(r);
        if (rect.isEmpty() || !parentWidget()) return QRect();
        const QPoint top = m_tree->viewport()->mapTo(parentWidget(), QPoint(0, rect.top()));
        const QRect inParent(geometry().right() - 1, top.y() - 1, 20, std::max(22, rect.height() + 2));
        return QRect(in->mapFromGlobal(parentWidget()->mapToGlobal(inParent.topLeft())), inParent.size());
    }
    return QRect();
}

void ScenePanel::showOnly(const QStringList& open)
{
    m_showOnly = true;
    m_showOnlyOpen = open;
    applyShowOnly();
}

void ScenePanel::showAll()
{
    m_showOnly = false;
    m_showOnlyOpen.clear();
}

void ScenePanel::applyShowOnly()
{
    if (!m_showOnly) return;
    // (the rows are walked from the top: a row is closed before the rows under it are looked at, and one of those that is open opens the rows above it again)
    const bool before = m_foldSyncing;
    m_foldSyncing = true;
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        QTreeWidgetItem* row = *i;
        if (row->childCount() == 0 || row->data(COL_NAME, ROLE_TYPE).toString() != "item") continue;
        const QString var = row->data(COL_NAME, ROLE_ITEM).toJsonObject()["var"].toString();
        // (nor is a call closed where the user is writing in it: a placeholder that is typed over is not one any more, and the row would close under the hand)
        const int line = foldLineOf(row);
        const bool open = m_showOnlyOpen.contains(var) || holdsPlaceholder(row) || (m_writingIn && line >= 0 && textMatchesScene() && m_writingIn(line));
        row->setExpanded(open);
        if (open)
            for (auto p = row->parent(); p; p = p->parent()) p->setExpanded(true);
    }
    m_foldSyncing = before;
}

QRect ScenePanel::placeholderRect(QWidget* in)
{
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        if ((*i)->data(COL_NAME, ROLE_TYPE).toString() != "hole") continue;
        bool shown = true;
        for (auto p = (*i)->parent(); p; p = p->parent()) shown = shown && p->isExpanded();
        if (!shown) continue;
        const QRect rect = m_tree->visualItemRect(*i);
        if (rect.isEmpty()) continue;
        return QRect(m_tree->viewport()->mapTo(in, QPoint(0, rect.top())), QSize(m_tree->viewport()->width(), rect.height()));
    }
    return QRect();
}

QRect ScenePanel::sectionRect(QWidget* in)
{
    for (QTreeWidgetItemIterator i(m_tree); *i; ++i)
    {
        if ((*i)->data(COL_NAME, ROLE_TYPE).toString() != "section") continue;
        const QRect rect = m_tree->visualItemRect(*i);
        if (rect.isEmpty()) continue;
        return QRect(m_tree->viewport()->mapTo(in, QPoint(0, rect.top())), QSize(m_tree->viewport()->width(), rect.height()));
    }
    return QRect();
}

QPoint ScenePanel::sectionGapPoint(const QString& prefix, QWidget* in)
{
    for (auto r : m_tree->findItems(prefix, Qt::MatchStartsWith | Qt::MatchRecursive, 0))
    {
        if (isShadow(r)) continue;
        const QRect rect = m_tree->visualItemRect(r);
        if (rect.isEmpty()) return QPoint();
        // (the circle is in the middle of the tree, on the line between this row and the one above it: see the gap of the tree widget)
        return m_tree->viewport()->mapTo(in, QPoint(m_tree->viewport()->width() / 2, rect.top()));
    }
    return QPoint();
}

QPoint ScenePanel::endGapPoint(QWidget* in)
{
    // (the circle of the gap after the last row that is shown: in the middle of the tree, on the bottom edge of that row)
    const int y = static_cast<SceneTree*>(m_tree)->endGapY();
    if (y <= 0) return QPoint();
    return m_tree->viewport()->mapTo(in, QPoint(m_tree->viewport()->width() / 2, y));
}

QRect ScenePanel::visibleRowRect(const QString& prefix, QWidget* in)
{
    for (auto r : m_tree->findItems(prefix, Qt::MatchStartsWith | Qt::MatchRecursive, 0))
    {
        if (isShadow(r)) continue;
        bool shown = true;
        for (auto p = r->parent(); p; p = p->parent()) shown = shown && p->isExpanded();
        if (!shown) return QRect();
        QRect rect = m_tree->visualItemRect(r);
        if (rect.isEmpty() || rect.bottom() > m_tree->viewport()->height() || rect.top() < 0)
        {
            m_tree->scrollToItem(r);
            rect = m_tree->visualItemRect(r);
        }
        if (rect.isEmpty()) return QRect();
        const QRect full(0, rect.top(), m_tree->viewport()->width(), rect.height());
        return QRect(m_tree->viewport()->mapTo(in, full.topLeft()), full.size());
    }
    return QRect();
}

void ScenePanel::addProperty(const QJsonObject& it, const QString& property)
{
    addPropertyAt(it, property, -1);
}

void ScenePanel::addPropertyAt(const QJsonObject& it, const QString& property, int atLine)
{
    if (!m_source) return;
    // (the rows must be of the text that is in the editor: the line it is written under comes from them)
    const QString current = md5Hex(m_source());
    const bool fresh = m_predicted ? m_predictedMd5 == current : m_scene["source_md5"].toString() == current;
    if (!fresh)
    {
        refuseOutOfDate();
        return;
    }
    const QString var = it["var"].toString();
    if (var.isEmpty()) return;
    const QStringList lines = m_source().split('\n');
    // The name: the property and a number (`stress_1`, then `stress_2` ...), one the script does not use yet
    const QString src = m_source();
    QString name;
    for (int n = 1;; ++n)
    {
        name = property + "_" + QString::number(n);
        if (!QRegularExpression("\\b" + QRegularExpression::escape(name) + "\\b").match(src).hasMatch()) break;
    }
    const QString text = name + " = " + var + "." + property;
    const int at = atLine >= 0 ? atLine : groupEnd(it);
    QList<TextEdit> edits;
    if (at < lines.size()) edits << TextEdit{at, 0, at, 0, text + "\n"};
    else edits << TextEdit{int(lines.size()) - 1, int(lines.last().size()), int(lines.size()) - 1, int(lines.last().size()), "\n" + text};
    m_selectNew = name;                 // (selected once it is a model of the script: a number is none, and the wait gives up)
    m_selectNewTries = 0;
    emit(editScript(edits, "Take " + property + " of " + var));
}

void ScenePanel::beginResultDrag(const QJsonObject& it, const QString& property, const QPoint& global)
{
    m_dragResult = it;
    m_dragResultName = property;
    m_dragResultOn = true;
    m_dragPython = QJsonObject();
    m_dragModels.clear();
    m_dragShadow = false;
    m_prepareTimer.stop();
    m_dragging = true;
    m_dropEdited = false;
    static_cast<SceneTree*>(m_tree)->beginExternalDrag(property, TypeIcons::icon("result", false, it["domain"].toString()), global);
}

void ScenePanel::moveResultDrag(const QPoint& global)
{
    if (m_dragResultOn) static_cast<SceneTree*>(m_tree)->moveExternalDrag(global);
}

void ScenePanel::finishResultDrag(const QPoint& global)
{
    if (!m_dragResultOn) return;
    static_cast<SceneTree*>(m_tree)->endExternalDrag(global, true);
    m_dragResultOn = false;            // (a drop has used it already; a drop that was not accepted leaves nothing behind)
    m_dragging = false;
}

void ScenePanel::dropResult(const QJsonObject& it, const QString& property, QTreeWidgetItem* over, int at)
{
    int line = -1;
    if (over)
    {
        QJsonObject target = over->data(COL_NAME, ROLE_ITEM).toJsonObject();
        if (target.contains("owner"))
        {
            const QJsonObject owner = itemByKey(target["owner"].toString());
            if (!owner.isEmpty()) target = owner;
        }
        if (!target.isEmpty() && target.contains("line"))
            line = at == DropAbove ? target["line"].toInt() - 1 : groupEnd(target);
    }
    addPropertyAt(it, property, line);
}

void ScenePanel::liveRenameSection(QTreeWidgetItem* row, const QString& typed)
{
    const QJsonObject so = row->data(COL_NAME, ROLE_ITEM).toJsonObject();
    const int line = so["line"].toInt() - 1;
    if (!m_sectionRename.active || m_sectionRename.line != line)
    {
        static const QRegularExpression heading(R"(^\s*#\s*(SECTION\b|%%))");
        const QString text = lineText(line);
        if (!heading.match(text).hasMatch())
        {
            refuseOutOfDate();
            return;
        }
        const QJsonArray span = so["span"].toArray();
        SectionRename r;
        r.active = true;
        r.line = line;
        r.original = so["name"].toString();
        r.current = r.original;
        r.col = span.size() == 4 ? span[1].toInt() : int(text.size());
        r.length = span.size() == 4 ? span[3].toInt() - span[1].toInt() : 0;
        // (`#SECTION` with no name yet: the name is written after a space)
        if (r.length == 0 && r.col > 0 && r.col <= text.size() && !text.at(r.col - 1).isSpace()) r.lead = " ";
        m_sectionRename = r;
    }
    QString name = typed;
    name.replace('\n', ' ');
    const QString written = m_sectionRename.lead + name;
    emit(editScriptLive(QList<TextEdit>{TextEdit{line, m_sectionRename.col, line, m_sectionRename.col + m_sectionRename.length, written}},
                        "Rename section"));
    m_sectionRename.length = int(written.size());
    m_sectionRename.current = name.trimmed();
    // The rows follow what is typed (the run that answers is on its way, and the tree can be built again before it comes)
    QJsonArray sections = m_scene["sections"].toArray();
    for (int s = 0; s < sections.size(); ++s)
    {
        QJsonObject o = sections[s].toObject();
        if (o["line"].toInt() - 1 != line) continue;
        const QString oldKey = sectionKey(s);
        o["name"] = name.trimmed();
        o["span"] = QJsonArray{line + 1, m_sectionRename.col, line + 1, m_sectionRename.col + m_sectionRename.length};
        sections[s] = o;
        m_scene["sections"] = sections;
        const QString newKey = sectionKey(s);
        if (newKey != oldKey)
        {
            if (m_expandState.contains(oldKey)) m_expandState[newKey] = m_expandState.take(oldKey);
            if (m_selectedKey == oldKey) m_selectedKey = newKey;
            for (auto& k : m_selectOrder) if (k == oldKey) k = newKey;
            row->setData(COL_NAME, ROLE_KEY, newKey);
            m_expandSaveTimer.start();
        }
        row->setData(COL_NAME, ROLE_ITEM, o);
        row->setData(COL_NAME, ROLE_RENAME, name.trimmed());
        row->setText(COL_NAME, name.trimmed().isEmpty() ? T("(unnamed section)") : name.trimmed());
        break;
    }
}

void ScenePanel::endSectionRename(bool keep)
{
    const SectionRename r = m_sectionRename;
    m_sectionRename = SectionRename();
    if (!keep) m_revertClock.start();
    // (Escape: the name it had before it was typed on)
    if (!keep && r.active)
        emit(editScriptLive(QList<TextEdit>{TextEdit{r.line, r.col, r.line, r.col + r.length, r.original}}, "Rename section"));
}

}   // namespace FielDes
