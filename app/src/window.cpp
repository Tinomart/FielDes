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
#include <QSignalBlocker>
#include <QActionGroup>
#include <QAbstractTextDocumentLayout>
#include <QDockWidget>
#include <QAbstractButton>
#include <QRadioButton>
#include <QSlider>
#include <QComboBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QApplication>
#include <QScreen>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QRegularExpression>
#include <QContextMenuEvent>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTreeWidget>
#include <QLineEdit>
#include <QPointer>
#include <QThread>
#include <QHelpEvent>
#include <QToolTip>
#include <iostream>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QPushButton>
#include <QScreen>
#include <QSplitter>
#include <QColorDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <memory>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QDir>
#include <QDirIterator>
#include <QClipboard>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLabel>
#include <QProgressBar>
#include <QStatusBar>
#include <QTimer>
#include <QFrame>
#include <QToolButton>
#include <QDateTime>
#include "fieldes/filememory.hpp"
#include "fieldes/outside.hpp"
#include <QUrl>
#include <chrono>
#include <cstdlib>
#include <thread>

#include "libfive/run_progress.hpp"
#include "libfive/step/step_progress.hpp"

#include "fieldes/fileassoc.hpp"
#include "fieldes/i18n.hpp"
#include "fieldes/window.hpp"
#include <QPointer>
#include "fieldes/automation.hpp"
#include "fieldes/documentation.hpp"
#include "fieldes/editor.hpp"
#include "fieldes/findbar.hpp"
#include "fieldes/icons.hpp"
#include "fieldes/regionformat.hpp"
#include "fieldes/theme.hpp"
#include "fieldes/tutorial.hpp"
#include "fieldes/focuscue.hpp"
#include "fieldes/modelling_suite.hpp"
#include "fieldes/scenetree.hpp"
#include "fieldes/script.hpp"
#include "fieldes/section.hpp"
#include "fieldes/shape.hpp"
#include "fieldes/shortcuts.hpp"
#include "fieldes/popout.hpp"
#include "fieldes/units.hpp"
#include "fieldes/view.hpp"

#include "libfive.h"

#define CHECK_UNSAVED() \
switch (checkUnsaved())                                                     \
{                                                                           \
    case QMessageBox::Save:     if (!onSave()) return false;                \
    case QMessageBox::Ok:       /* FALLTHROUGH */                           \
    case QMessageBox::Discard:  break;                                      \
    case QMessageBox::Cancel:   return false;                               \
    default:    assert(false);                                              \
}

namespace FielDes {

// (shape.cpp, in this namespace: the build of the program, and the render cache folder that is tidied by what the recent files hold)
QString fieldesBuildStamp();
void fieldesSetCacheOwner(const QString& path);
void fieldesSweepRenderCache(const QStringList& recent);

namespace {

// A field that is clicked into (or tabbed into) has all of its text selected, so that typing replaces it: every number and every name
// field of the program, the render settings, the resolution of a model, the spin boxes of the menus.  The script editor is no field.
class SelectAllOnFocus : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() != QEvent::FocusIn) return false;
        auto field = qobject_cast<QLineEdit*>(obj);
        if (!field || field->isReadOnly()) return false;
        const auto reason = static_cast<QFocusEvent*>(e)->reason();
        if (reason != Qt::MouseFocusReason && reason != Qt::TabFocusReason && reason != Qt::BacktabFocusReason &&
            reason != Qt::ShortcutFocusReason)
        {
            return false;       // (a field that gets the keyboard back after a rebuild keeps what is typed and where the cursor is)
        }
        // (after the click: the mouse press that gave the focus puts the cursor where it was pressed, and that comes after this)
        QPointer<QLineEdit> guard(field);
        QTimer::singleShot(0, field, [guard] {
            if (guard && guard->hasFocus() && !guard->hasSelectedText()) guard->selectAll();
        });
        return false;
    }
};

}   // anonymous namespace

static QString guideHtml()
{
    auto keys = [](const QString& id) {
        for (const auto& e : Shortcuts::entries())
        {
            if (e.id == id && e.action)
            {
                const QString t = Shortcuts::toText(e.action->shortcuts().mid(0, 1));
                return t.isEmpty() ? "<i>" + T("unbound") + "</i>" : "<b>" + t.toHtmlEscaped() + "</b>";
            }
        }
        return "<i>" + T("unbound") + "</i>";
    };
    // (every paragraph and list item is a text of its own, with %1, %2 for the keys: another language puts them elsewhere)
    auto li = [](const QString& s) { return "<li>" + s + "</li>"; };

    QString h;
    h += "<style>h2{margin-top:16px; margin-bottom:2px} li{margin-bottom:3px} td{padding:2px 14px 2px 0} "
         "code{background:#eee}</style>";
    h += "<h1>" + T("FielDes guide") + "</h1>";
    h += "<p>" + T("The script is the model. Whatever you do in the viewport is written into the script, so %1 undoes it. "
                   "The <b>docs</b> folder has the full documentation. <b>Help &gt; Guided tour</b> walks through the basics on the "
                   "program itself.").arg(keys("edit.undo")) + "</p>";

    h += "<h2>" + T("Making things") + "</h2><ul>";
    h += li(T("<b>Right-click</b> empty space in the viewport: <b>Primitives</b> -- <b>New 3D shape</b>, <b>New 2D shape</b>, <b>New 1D shape</b>, <b>New point</b>, "
              "<b>New surface</b> and <b>New field</b>, the most basic of each -- and <b>Parametric shapes</b> (a rounded box, a ring, noise, your own logic, custom blocks) "
              "write the call into the script where the cursor is "
              "(and select it, ready to drag); <b>Operations</b> work on the selected model and hold <b>Lattice</b>; <b>Engineering</b> has a category for "
              "each domain -- <b>Structural</b>, <b>Thermal</b>, <b>Fluid</b>, <b>Manufacturing</b> -- with what its analyses are given and the analyses and optimizations themselves. "
              "Right-click a model for the same <b>Operations</b> (offsets, moving, field math ...) on it and the <b>Engineering</b> analyses (static, modal, "
              "topology optimization, thermal, flow), written with that model as the argument. Whatever a menu entry "
              "writes that you did not give -- a force, a volume fraction, an element size -- it asks for first."));
    h += li(T("<b>The same menu opens in the text editor and in the model tree</b>: right-click a line of the script that defines "
              "a model, or its row in the tree, and it is as if you had right-clicked the model in the viewport. On a line with no "
              "model it is the menu of empty space, and what you make goes under that line."));
    h += li(T("<b>A field is not drawn</b>: select it in the model tree and the section viewer opens on it, showing its value at "
              "every point of a plane you can move through it. Fields can be multiplied, added ... like numbers "
              "(<code>a * b</code>, <code>2 ** a</code>); <code>field_from_body(part)</code> makes a field of a body's values."));
    h += li(T("Every kind of thing has its own colour and icon in the tree and the menus: "
              "<span style='color:#4aa8e8'><b>3D shape</b></span>, <span style='color:#35c4b3'><b>2D shape</b></span>, "
              "<span style='color:#82cc58'><b>field</b></span>, <span style='color:#b583ee'><b>surface</b></span>, "
              "<span style='color:#f4b73a'><b>point</b></span>, "
              "<span style='color:#c9a66b'><b>material</b></span>, <b>simulation</b> and the <b>conditions</b> it is given, in the colour of their domain "
              "(<span style='color:#ee6a5e'><b>structural</b></span>, <span style='color:#f08c2a'><b>thermal</b></span>, <span style='color:#6f86f2'><b>fluid</b></span>; "
              "the conditions in a lighter tint), "
              "<span style='color:#d4b43c'><b>lattice cell</b></span>. "
              "A model made by one of your own blocks has a small <b>f</b> badge."));
    h += li(T("<b>Every number can be a field</b>: <code>offset(part, 0.5)</code> and "
              "<code>offset(part, ramp(z_field(), (0, 40), (0.2, 2)))</code> are written alike. A point can stand "
              "where a coordinate goes: <code>distance_to_point(p)</code>."));
    h += "</ul>";

    h += "<h2>" + T("Model tree") + "</h2><ul>";
    h += li(T("<b>Click</b> a row to select it and see its code. <b>Eye</b>: show or hide."));
    h += li(T("<b>Nesting is the structure of the calls</b>: the models an operation is made of are its children, in the "
              "order of its arguments. A model that several statements use stands where it is defined, and a statement that uses it without holding it shows a <b>shadow</b> "
              "(half transparent): its own reference. Every nest, renest and denest is an edit "
              "of the arguments: <b>drag a row onto an operation</b> to make it one of its inputs (added to a <code>union</code> and the "
              "like; never a menu); drag it out of a call to take it out; drop it "
              "<b>between the children</b> of an operation to put it at that place among the arguments. Dragging a shadow moves "
              "only that reference. <b>Ctrl+drag</b> moves nothing: it puts a new shadow where it is dropped (a model nothing else uses stays a top-level row, and the call gets a <code># shadow: name</code> comment). A shadow cannot go above "
              "its original (the first statement that uses the model): a message explains it (once, however many shadows it is about, also "
              "when a whole statement is dragged above the original) and offers the fix, which makes the first use the original and "
              "leaves a reference at the old one. A "
              "field dropped on an operation takes the place of one of its numbers (<code>offset(plate, 1.0)</code> becomes "
              "<code>offset(plate, swell)</code>). Between two top-level rows a model moves in the script (with what it is made "
              "of, when that is defined later). Taking a model out of an operation that cannot do without it (fixed inputs) "
              "<b>deletes that operation</b>, after a question (default: Delete; it can be hidden). The bin button and "
              "%1 work on a shadow too: its reference is taken out. All of it is one undoable step.").arg(keys("view.delete")));
    h += li(T("A model sits under the statement that uses it only when it stands <b>directly above</b> it: any other row between them "
              "(another model, a variable, a loop, a function) separates them, so the tree always follows the order of the script, and the statement "
              "shows a shadow of the model. A loop, an <code>if</code> or a <code>with</code> is a user too: the models directly above it that it "
              "reads are inside its row."));
    h += li(T("<b>Several rows</b>: Ctrl+click adds one or takes it out, Shift+click selects from the last one clicked, "
              "as in a file list. In the viewport Ctrl+click does the same, and dragging draws a rectangle that selects "
              "every body lying wholly inside it (with Ctrl too: added to the selection). A click on empty space "
              "deselects all."));
    h += li(T("<b>Dragging a surface</b> of a model is always possible (selecting it gives it the numbers). The "
              "<b>gizmo button</b> (moves, rotates and scales) sets when the <b>gizmo</b> is shown: <b>click</b> (the "
              "default: while the model is selected), <b>never</b> or <b>always</b>; it has priority over a surface "
              "under it. <b>Lock button</b>: a locked model cannot be dragged at all; unlocked, it has the gizmo mode "
              "it had. The <b>dot</b> in the middle of a gizmo moves the model freely, in the plane facing the "
              "camera."));
    h += li(T("<b>Several models selected</b> are moved by one gizmo, at the middle of them, whatever gizmo mode "
              "each has when selected alone (a model with no numbers to move it by gets a gizmo line, in the mode it is "
              "in). The key <b>E</b> changes each one's own gizmo mode for when it is selected alone. A "
              "<b>locked</b> model cannot be in a selection of several: select it on its own to unlock it."));
    h += li(T("Keys (viewport focused; they work on all selected models): %1 goes round the gizmo modes (click, never, always), "
              "%2 lock / unlock, %3 show / hide, %4 render cache on / off, %5 shows only the selected, "
              "%6 deletes the selected models from the script. "
              "A toggle first puts all the selected models in its on state (shown, locked, cached) if they are "
              "not all in it; only then does it turn them all off.")
         .arg(keys("view.edit-toggle"), keys("view.edit-lock"), keys("view.visible"), keys("view.cache"), keys("view.isolate"))
         .arg(keys("view.delete")));
    h += li(T("<b>Rename</b>: double-click a name (or F2), type, Enter: every use in the script changes. "
              "<b>Render settings</b>: open the row and edit the region, resolution and quality as numbers."));
    h += li(T("A displayed expression gets a name first: <code>sphere(3)</code> becomes <code>sphere_1 = sphere(3)</code>."));
    h += li(T("<b>Reimport</b> reads a file again; the <b>bin</b> also clears its cache and handle edits."));
    h += li(T("Grey: hidden, or outside the render region."));
    h += "</ul>";

    h += "<h2>" + T("Viewport") + "</h2><ul>";
    h += li(T("Left-drag draws a selection rectangle, Shift+left-drag or middle-drag rotates, right-drag pans, the wheel zooms. "
              "Double-click frames a model or everything (%1).").arg(keys("view.frame-all")));
    h += li(T("Standard views (click the viewport first): front %1, right %2, top %3, isometric %4. The triad (top right) is "
              "clickable too.").arg(keys("view.std-front"), keys("view.std-right"), keys("view.std-top"), keys("view.std-iso")));
    h += li(T("%1 cancels a slow render. Screenshots: %2 (file), %3 (clipboard).")
                .arg(keys("view.cancel-render"), keys("file.export-screenshot"), keys("file.copy-screenshot")));
    h += "</ul>";

    h += "<h2>" + T("Section and result cards") + "</h2><ul>";
    h += li(T("%1 opens the section card: pick the axis, move the plane with the slider or its arrow, flip the kept side.")
                .arg(keys("view.section")));
    h += li(T("<b>Cut model</b> clips the geometry; <b>Field</b> paints the plane with the distance field, or with the "
              "analysis result inside the part."));
    h += li(T("<b>Whole elements</b> (with analysis elements shown) keeps elements whole at the plane."));
    h += li(T("The result card switches the field, magnifies the deformation and shows the solver's elements."));
    h += li(T("Hover a coloured model to read its value. Closing a legend (its x) stops the probing."));
    h += "</ul>";

    h += "<h2>" + T("Importing") + "</h2><ul>";
    h += li(T("%1 or drop a file on the window.").arg(keys("file.import-model")));
    h += li(T("<b>STEP</b>: every solid becomes a field, one part each; assemblies arrive assembled. Free-form faces "
              "are fitted and shaded by their deviation."));
    h += li(T("<code>exclude()</code> or <code>auto_exclude=True</code> locks the file's own exact surface (made a field) where the fit is poor."));
    h += li(T("<b>STL, OBJ, PLY, 3MF, GLB, glTF, FBX, OFF, DXF</b>: an exact distance field. Pass <code>file_units=</code> if the file is not in mm."));
    h += "</ul>";

    h += "<h2>" + T("Analysis") + "</h2><ul>";
    h += li(T("<code>static_analysis</code>, <code>modal_analysis</code>, <code>thermal_analysis</code>, "
              "<code>topology_optimization</code> and <code>fluid_analysis</code> work on any shape (mm, N, MPa)."));
    h += li(T("Supports and loads are shapes: <code>fixed(region)</code>, <code>force(region, (fx, fy, fz))</code>, "
              "<code>gravity()</code> -- and every kind of condition is an input of its own: "
              "<code>static_analysis(part, supports=[...], loads=[...])</code>."));
    h += li(T("Results are fields: write <code>result</code> on a line of its own to see it, or compute with it, as in <code>part - 0.02 * result.von_mises</code>."));
    h += li(T("An unchanged analysis is not solved again, in this session or the next: the result is kept and read back."));
    h += "</ul>";

    h += "<h2>" + T("Custom blocks") + "</h2><ul>";
    h += li(T("Put a <code>.py</code> file in the <b>blocks folder</b> (<i>Blocks folder</i> in the Settings menu "
              "opens it) and every function in it is there in every script, with its call tip "
              "and completion: <code>def perforate(body, hole_radius=2.0): ...</code>. Save the file and the scripts that "
              "use it run again. A block whose first argument is a model is in <b>Operations &rarr; Custom blocks</b>."));
    h += "</ul>";

    h += "<h2>" + T("Fields and lattices") + "</h2><ul>";
    h += li(T("Any shape is a field. <code>depth_below(part)</code>, <code>ramp()</code>, <code>fit(data)</code> and "
              "analysis results can drive offsets, thicknesses and lattices."));
    h += li(T("<code>lattice(body, cell_periodic('gyroid'), cell_size=8, thickness=t, skin=1.5)</code> fills a body; "
              "<code>density=</code> sets the share of material instead. A cell is <code>cell_periodic(kind)</code>, "
              "<code>cell_non_periodic(kind)</code>, <code>cell_custom(region, geometry)</code> (any geometry in a box), "
              "<code>cell_custom_truss(nodes, beams)</code> or <code>cell_custom_tpms(equation)</code>."));
    h += li(T("<code>colored(part, field)</code> paints a part by a field."));
    h += "</ul>";

    h += "<h2>" + T("Editor") + "</h2><ul>";
    h += li(T("Completion while typing (%1): a function gets its brackets. Find (%2), multiple cursors (Alt+click, %3).")
                .arg(keys("edit.complete"), keys("edit.find"), keys("edit.select-next-occurrence")));
    h += li(T("Go to definition (Ctrl+click, %1) also opens other files, in tabs. The first tab "
              "(&#9654;) is the script that is rendered, the others are only for editing; %2 goes back to it, %3 closes a tab.")
                .arg(keys("edit.go-to-definition"), keys("edit.back-to-script"), keys("edit.close-tab")));
    h += li(T("Breakpoint on a line: %1; continue: %2.").arg(keys("edit.toggle-breakpoint"), keys("edit.continue")));
    h += li(T("<b>Sections</b>: a comment <code>#SECTION Title</code> gets a fold arrow in the gutter; it folds everything up to "
              "the next <code>#SECTION</code> (typing <code>#sec</code> completes it)."));
    h += li(T("Text size: %1 and %2.").arg(keys("settings.font-bigger"), keys("settings.font-smaller")));
    h += "</ul>";

    h += "<h2>" + T("Keyboard shortcuts") + "</h2><p>" +
         T("Change them under Settings &rarr; Keyboard shortcuts (%1).").arg(keys("settings.keyboard-shortcuts")) + "</p><table>";
    QString category;
    for (const auto& e : Shortcuts::entries())
    {
        if (!e.action) continue;
        if (e.category != category)
        {
            category = e.category;
            QString title = category;
            if (!title.isEmpty()) title[0] = title[0].toUpper();
            h += "<tr><td colspan=2><br><b>" + T(title).toHtmlEscaped() + "</b></td></tr>";
        }
        QString name = e.action->text();
        name.remove('&');
        h += "<tr><td>" + name.toHtmlEscaped() + "</td><td>" +
             Shortcuts::toText(e.action->shortcuts()).toHtmlEscaped() + "</td></tr>";
    }
    h += "</table>";
    return h;
}

// The close button in the corner of a card (every card that has one names it ...Close): the pop-out button of the card stands to the left of it
static QWidget* closeButtonOf(QWidget* card)
{
    for (QToolButton* b : card->findChildren<QToolButton*>())
        if (b->objectName().endsWith("Close")) return b;
    return nullptr;
}

namespace Python { void forgetKeptMeshes(); }          // (python/interpreter.cpp: the triangle sets it keeps in memory)

void Window::clearCaches(bool announce)
{
    Python::forgetKeptMeshes();
    libfive_forget_kept_meshes();
    qint64 bytes = 0;
    for (const auto& f : QDir(Shape::renderCacheDir()).entryInfoList({"*.fdmesh"}, QDir::Files))
        bytes += f.size();
    const int n = Shape::clearRenderCache();
    // the field cache (field_cache.py) sits beside the render cache: a file or two to a field
    int fields = 0;
    const QDir fieldDir(QFileInfo(Shape::renderCacheDir()).absolutePath() + "/field-cache");
    for (const auto& f : fieldDir.entryInfoList({"*.fdtree", "*.fdfield", "*.part"}, QDir::Files))
    {
        bytes += f.size();
        if (f.suffix() == "fdfield") ++fields;
        QFile::remove(f.absoluteFilePath());
    }
    const QByteArray resultEnv = qgetenv("FIELDES_RESULT_CACHE_DIR");
    const QDir resultDir(!resultEnv.isEmpty() ? QString::fromLocal8Bit(resultEnv) : QFileInfo(Shape::renderCacheDir()).absolutePath() + "/result-cache");
    for (const auto& f : resultDir.entryInfoList({"*.fdresult", "*.json", "*.part"}, QDir::Files))
    {
        bytes += f.size();
        QFile::remove(f.absoluteFilePath());
    }
    for (const auto& d : QDir(resultDir.absoluteFilePath("manufacturing")).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
    {
        QDirIterator files(d.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext())
        {
            files.next();
            bytes += files.fileInfo().size();
        }
        QDir(d.absoluteFilePath()).removeRecursively();
    }
    if (announce)
        statusBar()->showMessage(T("Caches cleared: %1 kept mesh(es) and %2 kept field(s), %3 MB deleted")
                                     .arg(n).arg(fields).arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1), 8000);
}

namespace {
// (the window that Run again leaves behind takes no input while the new program starts)
class NoInput : public QObject
{
public:
    using QObject::QObject;
    bool eventFilter(QObject*, QEvent* e) override
    {
        switch (e->type())
        {
            case QEvent::KeyPress: case QEvent::ShortcutOverride: case QEvent::Shortcut: case QEvent::MouseButtonPress:
            case QEvent::MouseButtonDblClick: case QEvent::Wheel: case QEvent::Drop: e->accept(); return true;
            case QEvent::Close: e->ignore(); return true;
            default: return false;
        }
    }
};
}

void Window::runAgainAfresh()
{
    if (m_restarting) return;
    const QString root = QDir::tempPath() + "/fieldes-fresh/" + QString::number(QDateTime::currentMSecsSinceEpoch());
    QJsonObject o;
    o["file"] = filename;
    PopOut::dockAll(!automated);          // (as at closing: what is pulled out is remembered, and the new program pulls it out again)
    o["editor"] = editor->sessionState();
    o["camera"] = view->cameraSaved();
    o["geometry"] = QString::fromLatin1(saveGeometry().toBase64());
    o["state"] = QString::fromLatin1(saveState().toBase64());
    if (auto sp = qobject_cast<QSplitter*>(centralWidget())) o["splitter"] = QString::fromLatin1(sp->saveState().toBase64());
    QFile out(root + "/handoff.json");
    if (!QDir().mkpath(root + "/temp") || !out.open(QIODevice::WriteOnly) || out.write(QJsonDocument(o).toJson()) < 0)
    {
        statusBar()->showMessage(T("Run again: the new program did not start"), 8000);
        return;
    }
    out.close();
    clearCaches(false);          // (nor does a later start of the program read what was kept so far)
    settings.sync();

    // The new program gets its folders through its environment, which it takes from this one
    const std::vector<std::pair<QByteArray, QString>> given = {
        {"FIELDES_FRESH", out.fileName()},
        {"TEMP", QDir::toNativeSeparators(root + "/temp")},
        {"TMP", QDir::toNativeSeparators(root + "/temp")},
        {"TMPDIR", QDir::toNativeSeparators(root + "/temp")},
        {"FIELDES_RENDER_CACHE_DIR", QDir::toNativeSeparators(root + "/render-cache")},
        {"FIELDES_FIELD_CACHE_DIR", QDir::toNativeSeparators(root + "/field-cache")},
        {"FIELDES_RESULT_CACHE_DIR", QDir::toNativeSeparators(root + "/result-cache")},
        {"FIELDES_SCENE_CACHE_DIR", QDir::toNativeSeparators(root + "/scene-cache")},
        {"FIELDES_AUTOMATION", qEnvironmentVariable("FIELDES_AUTOMATION_AFTER_RESTART")},          // (a scripted test: what the new window does; none otherwise)
        {"FIELDES_AUTOMATION_AFTER_RESTART", QString()},
        {"FIELDES_LOG_FILE", qEnvironmentVariable("FIELDES_RESTART_LOG")},
    };
    std::vector<std::pair<QByteArray, QByteArray>> before;
    for (const auto& g : given)
    {
        before.push_back({g.first, qgetenv(g.first.constData())});
        if (g.second.isEmpty()) qunsetenv(g.first.constData()); else qputenv(g.first.constData(), g.second.toLocal8Bit());
    }
    const bool started = QProcess::startDetached(QCoreApplication::applicationFilePath(), QStringList());
    for (const auto& b : before)
    {
        if (b.second.isEmpty()) qunsetenv(b.first.constData()); else qputenv(b.first.constData(), b.second);
    }
    if (!started)
    {
        statusBar()->showMessage(T("Run again: the new program did not start"), 8000);
        return;
    }
    m_restarting = true;
    // (until the new window is there this one says that it is starting, and takes no input: what was typed now would not be in the new one)
    editor->showStarting(true);
    auto block = new NoInput(this);
    qApp->installEventFilter(block);
    const QString ready = root + "/ready";
    auto look = new QTimer(this);
    auto since = std::make_shared<QElapsedTimer>();
    since->start();
    connect(look, &QTimer::timeout, this, [this, look, block, ready, since] {
        if (QFile::exists(ready)) std::_Exit(0);          // (the new window has the text: this one is gone, with everything it held)
        if (since->elapsed() > 60000)
        {
            look->deleteLater();
            delete block;
            editor->showStarting(false);
            m_restarting = false;
            statusBar()->showMessage(T("Run again: the new program did not start"), 8000);
        }
    });
    look->start(100);
}

void Window::takeOver(const QString& handoff)
{
    QFile in(handoff);
    if (!in.open(QIODevice::ReadOnly)) return;
    const QJsonObject o = QJsonDocument::fromJson(in.readAll()).object();
    editor->wipeCaches();          // (the meshes and solved problems that come with the program are saved calculations: they stay unread)
    statusBar()->clearMessage();          // (the folders of this program are empty: "0 deleted" read as if nothing had been wiped)
    const QString file = o["file"].toString();
    if (!file.isEmpty() && loadFile(file)) setFilename(file);
    editor->restoreSession(o["editor"].toObject(), file);          // (every tab as it was, saved or not, with its history; a reload leaves the view where it is)
    restoreGeometry(QByteArray::fromBase64(o["geometry"].toString().toLatin1()));
    restoreState(QByteArray::fromBase64(o["state"].toString().toLatin1()));
    if (auto sp = qobject_cast<QSplitter*>(centralWidget())) sp->restoreState(QByteArray::fromBase64(o["splitter"].toString().toLatin1()));
    view->restoreCamera(o["camera"].toString());
    const QString ready = QFileInfo(handoff).absolutePath() + "/ready";
    QTimer::singleShot(200, this, [ready] { QFile f(ready); f.open(QIODevice::WriteOnly); });
}

Window::Window(Arguments args)
    : QMainWindow()
    , view(new View)
    , settings(QSettings::defaultFormat(), QSettings::UserScope, "FielDes", "FielDes")
{
    automated = !qEnvironmentVariable("FIELDES_AUTOMATION").isEmpty();
    qApp->installEventFilter(new SelectAllOnFocus(this));

    editor = new Editor(Language::LANGUAGE_PYTHON);

    // the first languageChanged signal happens at construction, when we're not yet connected
    onLanguageChanged();
    connect(editor, &Editor::languageChanged,
            this, &Window::onLanguageChanged);

    resize(QGuiApplication::primaryScreen()->availableGeometry().size() * 0.8);

    setAcceptDrops(true);

    auto layout = new QSplitter(args.vertical ? Qt::Vertical : Qt::Horizontal);

    if (args.vertical)
    {
        layout->addWidget(view);
        layout->addWidget(editor);
    }
    else
    {
        layout->addWidget(editor);
        layout->addWidget(view);
    }

    layout->setChildrenCollapsible(false);
    layout->setHandleWidth(1);
    layout->setStretchFactor(args.vertical ? 1 : 0, 0);
    layout->setStretchFactor(args.vertical ? 0 : 1, 1);
    {   // (maximized: the editor takes under a third of the screen, the model the rest)
        const auto room = QGuiApplication::primaryScreen()->availableGeometry();
        if (args.vertical) layout->setSizes({int(room.height() * 0.70), int(room.height() * 0.30)});   // (view, editor)
        else layout->setSizes({int(room.width() * 0.30), int(room.width() * 0.70)});
    }
    editor->setMinimumWidth(320);
    setCentralWidget(layout);
    // Every major element can be pulled out into a window of its own and put back (popout.hpp): the code editor and the viewport here, the console in the editor, the cards in the viewport
    PopOut::attach(editor, T("Code editor"), "editor");
    PopOut::attach(view, T("Viewport"), "viewport");

    // Sync document modification state with window
    connect(editor, &Editor::modificationChanged,
            this, &QWidget::setWindowModified);

    // Sync settings from script to viewport
    connect(editor, &Editor::settingsChanged,
            view, &View::onSettingsFromScript);

    // Always run the autoload check, looking at the local
    // variable to decide whether or not to actually
    // reload the file.
    m_stepReload.setSingleShot(true);
    m_stepReload.setInterval(1500);           // (a program writing the file takes a moment; some replace it)
    connect(&m_stepWatcher, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
        if (!m_stepChanged.contains(path)) m_stepChanged << path;
        if (QFileInfo::exists(path) && !m_stepWatcher.files().contains(path)) m_stepWatcher.addPath(path);
        m_stepReload.start();
    });
    connect(&m_stepReload, &QTimer::timeout, this, [this]{
        QStringList names;
        for (const auto& p : m_stepChanged) names << QFileInfo(p).fileName();
        m_stepChanged.clear();
        statusBar()->showMessage(T("Reloading: %1 changed on disk").arg(names.join(", ")), 6000);
        editor->onTextChangedDebounce();
    });
    // The custom blocks: a script that uses a block runs again when the file that defines it is saved
    m_blocksReload.setSingleShot(true);
    m_blocksReload.setInterval(500);
    connect(&m_blocksWatcher, &QFileSystemWatcher::fileChanged, this, [this](const QString& path) {
        if (!m_blocksChanged.contains(path)) m_blocksChanged << path;
        if (QFileInfo::exists(path) && !m_blocksWatcher.files().contains(path)) m_blocksWatcher.addPath(path);
        m_blocksReload.start();
    });
    connect(&m_blocksWatcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString& path) {
        if (!m_blocksChanged.contains(path)) m_blocksChanged << path;
        m_blocksReload.start();
    });
    connect(&m_blocksReload, &QTimer::timeout, this, [this]{
        QStringList names;
        for (const auto& p : m_blocksChanged) names << QFileInfo(p).fileName();
        m_blocksChanged.clear();
        watchBlocks();      // (files that came or went)
        view->reloadMenuCatalog();          // (the right-click menus list the blocks of the folder as it is now: a block that was saved, changed or removed shows there at once)
        // (only a script that uses a block of the folder is run again)
        if (editor->callSupport("blocks_used", editor->getScript(), nullptr) != "1") return;
        statusBar()->showMessage(T("Running the script again: %1 changed").arg(names.join(", ")), 6000);
        editor->onTextChangedDebounce();
    });
    connect(&watcher, &QFileSystemWatcher::fileChanged,
            this, &Window::onAutoLoad);
    connect(&watcher, &QFileSystemWatcher::directoryChanged,
            this, &Window::onAutoLoadPath);


    // Connect drag start + end signals, so the user can't edit
    // the script while dragging in the 3D viewport
    connect(view, &View::dragStart, editor, &Editor::onDragStart);
    connect(view, &View::dragEnd, editor, &Editor::onDragEnd);
    connect(view, &View::newPointWait, editor, &Editor::wantOutline);

    // Escape cancels any in-progress render, as an escape hatch for a
    // shape that's too expensive to mesh at the current resolution/bounds
    // (previously the only way out of a long render was to kill the application
    // entirely, losing unsaved work).
    auto cancel_render = new QAction(T("Leave mode"), this);
    Shortcuts::add(cancel_render, "view.cancel-render", {QKeySequence(Qt::Key_Escape)});
    addAction(cancel_render);
    // Escape leaves the innermost special mode first -- a line being drawn on the work plane, its drawing mode, its view, then the section view --, one step at a time; with none
    // of them on it cancels the render, as it always did
    connect(cancel_render, &QAction::triggered, this, [this] {
        if (view->exitMode()) return;
        if (m_sectionToggle && m_sectionToggle->isChecked())
        {
            m_sectionToggle->setChecked(false);
            return;
        }
        if (!view->isRendering())
        {
            auto panel = view->scenePanel();
            if (panel && panel->selectUp()) return;
        }
        onCancelRender();
    });

    // Autosave every 5 seconds if there are unsaved changes and we have
    // a real file to save to (there was no autosave at first, so a
    // frozen/force-closed session could lose all unsaved work).
    autosaveTimer.setInterval(5000);
    connect(&autosaveTimer, &QTimer::timeout, this, &Window::onAutosave);
    autosaveTimer.start();

    // File menu
    auto file_menu = menuBar()->addMenu(T("&File"));

    auto new_action = file_menu->addAction(T("New"));
    Shortcuts::add(new_action, "file.new", QKeySequence::keyBindings(QKeySequence::New));
    connect(new_action, &QAction::triggered, this, &Window::onNew);

    auto open_action = file_menu->addAction(T("Open..."));
    Shortcuts::add(open_action, "file.open", QKeySequence::keyBindings(QKeySequence::Open));
    connect(open_action, &QAction::triggered, this, &Window::onOpen);

    recent_menu = file_menu->addMenu(T("Open recent"));
    updateRecentMenu();

    // The examples are small scripts that show how the features work: they have their own entry in the menu
    auto example_action = file_menu->addAction(T("Open example file..."));
    Shortcuts::add(example_action, "file.open-example", {});
    connect(example_action, &QAction::triggered, this, &Window::onOpenExample);

    auto import_action = file_menu->addAction(T("Import model..."));
    Shortcuts::add(import_action, "file.import-model", {QKeySequence(Qt::CTRL | Qt::Key_I)});
    connect(import_action, &QAction::triggered, this, &Window::onImportModel);

    auto open_viewer = file_menu->addAction(T("Open as viewer..."));
    Shortcuts::add(open_viewer, "file.open-viewer", {});
    connect(open_viewer, &QAction::triggered, this, &Window::onOpenViewer);

    // Add a "Revert to saved" item, which is only enabled if there are
    // unsaved changes and there's an existing filename to load from.
    auto default_action = file_menu->addAction(T("Load default script"));
    default_action->setToolTip(T("Load the default script"));
    connect(default_action, &QAction::triggered, this, &Window::onLoadDefault);

    auto revert_action = file_menu->addAction(T("Revert to saved"));
    Shortcuts::add(revert_action, "file.revert", {});
    connect(revert_action, &QAction::triggered, this, &Window::onRevert);
    connect(editor, &Editor::modificationChanged,
            revert_action, [=](bool changed){
                revert_action->setEnabled(
                        changed && !this->filename.isEmpty()); });
    revert_action->setEnabled(false);

    file_menu->addSeparator();

    auto save_action = file_menu->addAction(T("Save"));
    Shortcuts::add(save_action, "file.save", QKeySequence::keyBindings(QKeySequence::Save));
    connect(save_action, &QAction::triggered, this, &Window::onSave);

    auto save_as_action = file_menu->addAction(T("Save as..."));
    // (Ctrl+Shift+S makes a new symmetry at the cursor now -- View > New symmetry --; Save As is in the menu, and its shortcut can be set in Settings > Shortcuts)
    Shortcuts::add(save_as_action, "file.save-as", {});
    connect(save_as_action, &QAction::triggered, this, &Window::onSaveAs);

    // The script as a block of one's own: a function in a file of the blocks folder, so that the whole model is one call in any script and an entry of the right-click menus
    auto save_block_action = file_menu->addAction(T("Save as block"));
    save_block_action->setToolTip(T("Save this script as a custom block: a function in a file of the blocks folder, so that the whole model is one call in any script and an entry of the right-click menus"));
    connect(save_block_action, &QAction::triggered, this, [this]{ saveAsCustomBlock(false); });

    file_menu->addSeparator();

    auto export_action = file_menu->addAction(T("Export mesh..."));
    // (Ctrl+E is the shortcut of extruding a 2D shape: see view.extrude)
    Shortcuts::add(export_action, "file.export-stl",
                   {QKeySequence(Qt::Key_F7), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_E)});
    connect(export_action, &QAction::triggered, this, &Window::onExport);

    // The files that the selected model can be written to: a mesh of its surface, a field on a grid, the finite-element model and the results of an analysis, a mesh for another
    // solver.  (A file is made here, in the File menu: the right-click menus of the viewport write code)
    auto export_model_menu = file_menu->addMenu(T("Export model"));
    export_model_menu->setToolTipsVisible(true);
    export_model_menu->setToolTip(T("What can be written of the selected model to a file: a mesh of its surface, a field on a grid, the finite-element model and the results of an "
                                    "analysis, a mesh for another solver"));
    connect(export_model_menu, &QMenu::aboutToShow, this, [this, export_model_menu] {
        export_model_menu->clear();
        const int line = view->scenePanel()->selectedModelLine();
        if (line < 0)
        {
            export_model_menu->addAction(T("Select a model first"))->setEnabled(false);
            return;
        }
        view->addExportEntries(export_model_menu, line);
    });

    auto export_app_action = file_menu->addAction(T("Export as app..."));
    export_app_action->setToolTip(T("Bundle this script, its custom blocks and the files it needs into one .fieldesapp file: whoever opens it sees a form of the inputs the script declares (app.number, app.file, ...), a Run button and the files that were made"));
    connect(export_app_action, &QAction::triggered, this, &Window::onExportApp);
    auto preview_app_action = file_menu->addAction(T("Preview as app"));
    preview_app_action->setToolTip(T("Open this script in the window a person who runs it as an app sees: the form of its inputs"));
    connect(preview_app_action, &QAction::triggered, this, &Window::onPreviewApp);

    auto shot_action = file_menu->addAction(T("Export screenshot..."));
    Shortcuts::add(shot_action, "file.export-screenshot", {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E)});
    connect(shot_action, &QAction::triggered, this, [this]{
        const QImage img = view->grabFramebuffer();
        QString f = QFileDialog::getSaveFileName(this, T("Export screenshot"),
                FileMemory::start("screenshot", workingDirectory()), T("PNG image (*.png);;JPEG image (*.jpg)"));
        if (f.isEmpty()) return;
        if (QFileInfo(f).suffix().isEmpty()) f += ".png";
        FileMemory::remember("screenshot", f);
        if (img.save(f))
        {
            statusBar()->showMessage(T("Screenshot saved to %1").arg(QDir::toNativeSeparators(f)), 6000);
        }
        else
        {
            QMessageBox::warning(this, "FielDes", T("Could not save the screenshot to\n%1").arg(f));
        }
    });
    auto copy_shot = file_menu->addAction(T("Copy screenshot"));
    copy_shot->setToolTip(T("Copy screenshot to clipboard"));
    Shortcuts::add(copy_shot, "file.copy-screenshot", {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C)});
    connect(copy_shot, &QAction::triggered, this, [this]{
        QGuiApplication::clipboard()->setImage(view->grabFramebuffer());
        statusBar()->showMessage(T("Screenshot copied to the clipboard"), 4000);
    });

    file_menu->addSeparator();

    auto quit_action = file_menu->addAction(T("Quit"));
    Shortcuts::add(quit_action, "file.quit", {QKeySequence(Qt::CTRL | Qt::Key_Q)});
    connect(quit_action, &QAction::triggered, this, &Window::onQuit);

    // Settings menu: built here, added to the menu bar after View (the things the user sets once)
    auto settings_menu = new QMenu(T("&Settings"), this);
    {
        auto shortcuts_action = settings_menu->addAction(T("Keyboard shortcuts..."));
        Shortcuts::add(shortcuts_action, "settings.keyboard-shortcuts",
                       {QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_S)});
        connect(shortcuts_action, &QAction::triggered, this, [this]{
            ShortcutDialog d(this);
            d.exec();
        });
        settings_menu->addSeparator();
        auto show_blocks = settings_menu->addAction(T("Blocks folder"));
        show_blocks->setToolTip(T("Open the folder whose Python files are your custom blocks: every function in them is there in every script"));
        connect(show_blocks, &QAction::triggered, this, [this]{
            if (m_blocksFolder.isEmpty()) watchBlocks();
            QDir().mkpath(m_blocksFolder);
            openOutsideProgram(QUrl::fromLocalFile(m_blocksFolder));
        });
        settings_menu->addSeparator();
        // A double click on a .fieldesapp file opens FielDes's app window (the installers do this too; a downloaded folder does not)
        // The message that says an edge was removed (ScenePanel::removeLostEdges) has "Don't show this again" in it: this entry turns it on again
        auto lost_notice = settings_menu->addAction(T("Edge removal notice"));
        lost_notice->setToolTip(T("An edge that can no longer follow its object is removed from the script, and a message says so"));
        lost_notice->setCheckable(true);
        lost_notice->setChecked(settings.value("notify/lostEdges", true).toBool());
        connect(lost_notice, &QAction::toggled, this, [this](bool on){ settings.setValue("notify/lostEdges", on); });
        {
            auto* suite_menu = settings_menu->addMenu(T("Modelling suite"));
            suite_menu->setToolTip(T("Which modelling style the menus offer: the smooth bodies, the low poly bodies (every point an edge point), or both"));
            auto* suite_group = new QActionGroup(suite_menu);
            const QString suite_now = settings.value("modelling/suite", "both").toString();
            auto add_suite = [this, suite_menu, suite_group, suite_now](const QString& label, const QString& tip, const QString& key) {
                auto* a = suite_menu->addAction(label);
                a->setToolTip(tip);
                a->setCheckable(true);
                a->setActionGroup(suite_group);
                a->setChecked(suite_now == key || (key == "both" && suite_now != "smooth" && suite_now != "low poly"));
                connect(a, &QAction::triggered, this, [this, key]{
                    settings.setValue("modelling/suite", key);
                    qunsetenv("FIELDES_MODELLING_SUITE");
                    view->reloadMenuCatalog();
                });
            };
            add_suite(T("Smooth"), T("The menus offer the smooth bodies only: spline points and rounded surfaces"), "smooth");
            add_suite(T("Low poly"), T("The menus offer the low poly bodies only: every point an edge point, flat faces and sharp corners"), "low poly");
            add_suite(T("Both"), T("The menus offer both styles (the default)"), "both");
        }
        auto assoc_action = settings_menu->addAction(T("Open app files"));
        assoc_action->setToolTip(T("Make a double click on an app file (.fieldesapp) open it in FielDes"));
        assoc_action->setCheckable(true);
        assoc_action->setChecked(FileAssociation::isRegistered());
        connect(assoc_action, &QAction::triggered, this, [this, assoc_action]{
            QString why;
            if (FileAssociation::registerForUser(&why))
                statusBar()->showMessage(T("A double click on a .fieldesapp file opens it in FielDes now."), 6000);
            else
                QMessageBox::warning(this, "FielDes", T("The file type could not be registered: %1").arg(why));
            assoc_action->setChecked(FileAssociation::isRegistered());
        });
        settings_menu->addSeparator();
    }

    // Edit menu
    auto edit_menu = menuBar()->addMenu(T("&Edit"));
    auto undo_action = edit_menu->addAction(T("Undo"));
    undo_action->setEnabled(false);
    Shortcuts::add(undo_action, "edit.undo", QKeySequence::keyBindings(QKeySequence::Undo));
    connect(undo_action, &QAction::triggered, editor, &Editor::undo);
    connect(editor, &Editor::undoAvailable, undo_action, &QAction::setEnabled);
    connect(editor, &Editor::notice, this, [this](const QString& text) { statusBar()->showMessage(text, 6000); });

    auto redo_action = edit_menu->addAction(T("Redo"));
    redo_action->setEnabled(false);
    Shortcuts::add(redo_action, "edit.redo", QKeySequence::keyBindings(QKeySequence::Redo));
    connect(redo_action, &QAction::triggered, editor, &Editor::redo);
    connect(editor, &Editor::redoAvailable, redo_action, &QAction::setEnabled);

    edit_menu->addSeparator();

    {   // IDE commands, all acting on the script editor
        // (the tab being edited: the script, or a file opened from it; looked up when the command runs)
        auto script = [this]{ return editor->scriptWidget(); };
        auto find_bar = [this]{ return editor->findBar(); };
        const QHash<QString, QString> longer = {
            {T("Add next occurrence"), T("Add next occurrence to selection (multi-cursor); link the selected models")},
            {T("Back to script"), T("Back to the rendered script")},
            {T("Split call"), T("Split the call over lines")},
            {T("Join call"), T("Join the call onto one line")},
            {T("Pause or resume"), T("Pause / continue the script")},
            {T("Run again"), T("Run the script again")},
            {T("Terminate script"), T("Terminate the script")},
            {T("Toggle breakpoint"), T("Toggle breakpoint on this line")},
            {T("Continue"), T("Continue from the breakpoint")},
            {T("Toggle fold"), T("Fold / unfold at cursor")},
            {T("Enlarge text"), T("Enlarge the editor text")},
            {T("Shrink text"), T("Shrink the editor text")},
        };
        auto cmd = [&](QMenu* m, const QString& id, const QString& text,
                       QList<QKeySequence> keys, auto&& fn) {
            auto a = m->addAction(text);
            if (longer.contains(text)) a->setToolTip(longer.value(text));
            Shortcuts::add(a, id, keys);
            connect(a, &QAction::triggered, this, fn);
            return a;
        };
        auto find_menu = edit_menu->addMenu(T("Find"));
        cmd(find_menu, "edit.find", T("Find..."), {QKeySequence(Qt::CTRL | Qt::Key_F)},
            [=]{ find_bar()->showFind(); });
        cmd(find_menu, "edit.replace", T("Find and replace..."), {QKeySequence(Qt::CTRL | Qt::Key_H)},
            [=]{ find_bar()->showReplace(); });
        cmd(find_menu, "edit.find-next", T("Find next"), {QKeySequence(Qt::Key_F3)},
            [=]{ find_bar()->findNext(); });
        cmd(find_menu, "edit.find-previous", T("Find previous"), {QKeySequence(Qt::SHIFT | Qt::Key_F3)},
            [=]{ find_bar()->findPrevious(); });
        cmd(find_menu, "edit.select-next-occurrence", T("Add next occurrence"),
            {QKeySequence(Qt::CTRL | Qt::Key_D)}, [=]{
                // (the same key in the viewport and the model tree: a linked copy of every selected model, under it -- Shift+D is the plain copy)
                QWidget* f = QApplication::focusWidget();
                if (f && view && (f == view || view->isAncestorOf(f)) && !qobject_cast<QLineEdit*>(f))
                    view->scenePanel()->duplicateLinkedSelected();
                else
                    script()->selectNextOccurrence();
            });

        auto nav_menu = edit_menu->addMenu(T("Go to"));
        cmd(nav_menu, "edit.go-to-definition", T("Go to definition"), {QKeySequence(Qt::Key_F12)},
            [=]{ script()->goToDefinitionAtCursor(); });
        cmd(nav_menu, "edit.go-to-line", T("Go to line..."), {QKeySequence(Qt::CTRL | Qt::Key_G)},
            [=]{ script()->promptGoToLine(); });
        nav_menu->addSeparator();
        cmd(nav_menu, "edit.back-to-script", T("Back to script"), {QKeySequence(Qt::ALT | Qt::Key_Left)},
            [=]{ editor->showScriptTab(); editor->scriptWidget()->setFocus(); });
        cmd(nav_menu, "edit.next-tab", T("Next tab"), {QKeySequence(Qt::CTRL | Qt::Key_PageDown)},
            [=]{ editor->nextTab(); });
        cmd(nav_menu, "edit.previous-tab", T("Previous tab"), {QKeySequence(Qt::CTRL | Qt::Key_PageUp)},
            [=]{ editor->previousTab(); });
        cmd(nav_menu, "edit.close-tab", T("Close tab"), {QKeySequence(Qt::CTRL | Qt::Key_W)},
            [=]{ editor->closeCurrentTab(); });

        auto lines_menu = edit_menu->addMenu(T("Lines"));
        cmd(lines_menu, "edit.toggle-comment", T("Toggle comment"), {QKeySequence(Qt::CTRL | Qt::Key_Slash)},
            [=]{ script()->toggleComment(); });
        cmd(lines_menu, "edit.duplicate-lines", T("Duplicate line(s)"),
            {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D)}, [=]{ script()->duplicateLines(); });
        cmd(lines_menu, "edit.delete-lines", T("Delete line(s)"),
            {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K)}, [=]{ script()->deleteLines(); });
        cmd(lines_menu, "edit.split-call", T("Split call"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Return)},
            [=]{ script()->reformatCall(false); });
        cmd(lines_menu, "edit.join-call", T("Join call"), {QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_J)},
            [=]{ script()->reformatCall(true); });
        cmd(lines_menu, "edit.move-lines-up", T("Move line(s) up"), {QKeySequence(Qt::ALT | Qt::Key_Up)},
            [=]{ script()->moveLinesUp(); });
        cmd(lines_menu, "edit.move-lines-down", T("Move line(s) down"), {QKeySequence(Qt::ALT | Qt::Key_Down)},
            [=]{ script()->moveLinesDown(); });

        cmd(edit_menu, "edit.pause-script", T("Pause or resume"), {QKeySequence(Qt::Key_F6)},
            [=]{ editor->togglePause(); });
        cmd(edit_menu, "edit.retry-script", T("Run again"), {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F5)},
            [=]{ editor->retryRun(); });
        cmd(edit_menu, "edit.terminate-script", T("Terminate script"), {QKeySequence(Qt::SHIFT | Qt::Key_F5)},
            [=]{ editor->terminateRun(); });

        auto break_menu = edit_menu->addMenu(T("Breakpoints"));
        cmd(break_menu, "edit.toggle-breakpoint", T("Toggle breakpoint"),
            {QKeySequence(Qt::Key_F9)}, [=]{ script()->toggleBreakpointAtCursor(); });
        cmd(break_menu, "edit.continue", T("Continue"),
            {QKeySequence(Qt::Key_F8)}, [=]{ editor->continueRun(); });
        cmd(break_menu, "edit.clear-breakpoints", T("Remove all breakpoints"), {},
            [=]{ script()->clearBreakpoints(); });

        auto fold_menu = edit_menu->addMenu(T("Folding"));
        cmd(fold_menu, "edit.fold-toggle", T("Toggle fold"),
            {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_BracketLeft)}, [=]{ script()->toggleFoldAtCursor(); });
        cmd(fold_menu, "edit.fold-all", T("Fold all"),
            {QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_0)}, [=]{ script()->foldAll(); });
        cmd(fold_menu, "edit.unfold-all", T("Unfold all"),
            {QKeySequence(Qt::CTRL | Qt::Key_K, Qt::CTRL | Qt::Key_J)}, [=]{ script()->unfoldAll(); });

        cmd(edit_menu, "edit.complete", T("Autocomplete"), {QKeySequence(Qt::CTRL | Qt::Key_Space)},
            [=]{ script()->setFocus(); script()->triggerCompletion(); });
        // (the text size is a setting: Ctrl++ and Ctrl+-, also on the numeric keypad)
        cmd(settings_menu, "settings.font-bigger", T("Enlarge text"),
            {QKeySequence(Qt::CTRL | Qt::Key_Plus), QKeySequence(Qt::CTRL | Qt::KeypadModifier | Qt::Key_Plus)},
            [=]{ script()->zoomInFont(); });
        cmd(settings_menu, "settings.font-smaller", T("Shrink text"),
            {QKeySequence(Qt::CTRL | Qt::Key_Minus), QKeySequence(Qt::CTRL | Qt::KeypadModifier | Qt::Key_Minus)},
            [=]{ script()->zoomOutFont(); });
        // (light or dark, and the colours of the window and the editor by hand: a setting, with the text size beside it)
        auto theme_action = settings_menu->addAction(T("Theme..."));
        theme_action->setToolTip(T("Light or dark, and the colours of the window and the editor chosen by hand"));
        Shortcuts::add(theme_action, "settings.theme", {});
        connect(theme_action, &QAction::triggered, this, [this] { openThemeDialog(); });
        // (the equations of the analyses, and the solvers of your own)
        auto solver_action = settings_menu->addAction(T("Solver..."));
        solver_action->setToolTip(T("The equations the analyses solve, written as Python; add a solver of your own, or change the equations of a copy of one"));
        Shortcuts::add(solver_action, "settings.solver", {});
        connect(solver_action, &QAction::triggered, this, [this] { openSolverDialog(); });
        // (the units numbers are shown in -- the ruler, the cards of results, the work plane -- and the length unit mesh files are written in)
        auto units_action = settings_menu->addAction(T("Units..."));
        units_action->setToolTip(T("The units numbers are shown in -- length, force, stress, mass, temperature -- and the length unit mesh files are written in"));
        Shortcuts::add(units_action, "settings.units", {});
        connect(units_action, &QAction::triggered, this, [this] { openUnitsDialog(); });
    }

    auto autoload_action = settings_menu->addAction(T("Automatically reload changes"));
    connect(autoload_action, &QAction::triggered, this,
            [&](bool b) { autoreload = b; });
    autoload_action->setCheckable(true);

    connect(this, &Window::setAutoload, autoload_action,
            [=](bool b) { autoload_action->setChecked(b);
                          this->autoreload = b; });

    settings_menu->addSeparator();

    // View menu
    auto view_menu = menuBar()->addMenu(T("&View"));
    auto view_shown = view_menu->addMenu(T("Display"));
    auto view_cards = view_menu->addMenu(T("Cards"));
    auto view_plane = view_menu->addMenu(T("Drawing aids"));
    auto view_camera = view_menu->addMenu(T("Camera"));
    auto view_selected = view_menu->addMenu(T("Selection"));
    for (QMenu* group : {view_shown, view_cards, view_plane, view_camera, view_selected}) group->setToolTipsVisible(true);
    auto show_axes_action = view_shown->addAction(T("Origin axes"));
    show_axes_action->setCheckable(true);
    connect(show_axes_action, &QAction::toggled, [this](bool b){
        view->showAxes(b);
        settings.setValue("show-axes", b);
    });
    show_axes_action->setChecked(settings.value("show-axes", true).toBool());

    auto show_triad_action = view_shown->addAction(T("Orientation triad"));
    show_triad_action->setCheckable(true);
    connect(show_triad_action, &QAction::toggled, [this](bool b){
        view->showTriad(b);
        settings.setValue("show-triad", b);
    });
    show_triad_action->setChecked(settings.value("show-triad", true).toBool());

    auto show_legends_action = view_shown->addAction(T("Legends"));
    show_legends_action->setCheckable(true);
    connect(show_legends_action, &QAction::toggled, [this](bool b){
        view->showLegends(b);
        settings.setValue("show-legends", b);
    });
    show_legends_action->setChecked(settings.value("show-legends", true).toBool());

    auto show_bbox_action = view_shown->addAction(T("Bounding boxes"));
    show_bbox_action->setCheckable(true);
    connect(show_bbox_action, &QAction::toggled, [this](bool b) {
        view->showBBox(b);
        settings.setValue("show-bounding-box", b);
    });
    show_bbox_action->setChecked(settings.value("show-bounding-box", false).toBool());

    auto perspective_action = new QAction(T("Perspective"), nullptr);
    auto ortho_action = new QAction(T("Orthographic"), nullptr);
    auto proj_menu = new QMenu(T("Projection"));
    proj_menu->addAction(perspective_action);
    proj_menu->addAction(ortho_action);
    perspective_action->setCheckable(true);
    ortho_action->setCheckable(true);
    auto projection = new QActionGroup(proj_menu);
    projection->addAction(perspective_action);
    projection->addAction(ortho_action);
    connect(perspective_action, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->toPerspective();
        settings.setValue("projection", "perspective");
    });
    connect(ortho_action, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->toOrthographic();
        settings.setValue("projection", "orthographic");
    });
    view_camera->addMenu(proj_menu);
    {   // The terminal under the editor is always there (Python typed in, run among the names of the script): this puts the cursor in the line it is typed in
        auto console_action = view_cards->addAction(T("Console"));
        console_action->setToolTip(T("A console under the editor: type Python and run it among the names of the script that ran last and of the library"));
        Shortcuts::add(console_action, "view.console", {QKeySequence(Qt::CTRL | Qt::Key_QuoteLeft)});
        connect(console_action, &QAction::triggered, this, [this] { editor->focusConsole(); });
    }
    // (orthographic is the default -- this is a CAD program: a part is read without perspective; the choice of the menu is kept)
    if (settings.value("projection", "orthographic").toString() == "perspective")
        perspective_action->setChecked(true);
    else
        ortho_action->setChecked(true);

    auto turn_y_up = new QAction(T("Turntable (Y up)"), nullptr);
    auto turn_z_up = new QAction(T("Turntable (Z up)"), nullptr);
    auto rotation_menu = new QMenu(T("Rotation mode"));
    rotation_menu->addAction(turn_y_up);
    rotation_menu->addAction(turn_z_up);
    turn_z_up->setCheckable(true);
    turn_y_up->setCheckable(true);
    auto rot_mode = new QActionGroup(rotation_menu);
    rot_mode->addAction(turn_y_up);
    rot_mode->addAction(turn_z_up);
    // (the Z axis points up -- the library's own axis -- unless the user chose Y up: the choice is stored under its own key, only
    // when it is made -- the old "rotation" key was written at every start, so it says nothing about a choice)
    // (a scripted test -- FIELDES_AUTOMATION -- turns the view without writing the choice: it runs on the user's own settings)
    connect(turn_z_up, &QAction::triggered, [this](bool) {
        view->toTurnZ();
        if (!qEnvironmentVariableIsSet("FIELDES_AUTOMATION")) settings.setValue("up-axis", "z");
    });
    connect(turn_y_up, &QAction::triggered, [this](bool) {
        view->toTurnY();
        if (!qEnvironmentVariableIsSet("FIELDES_AUTOMATION")) settings.setValue("up-axis", "y");
    });
    settings_menu->addMenu(rotation_menu);
    const bool y_is_up = settings.value("up-axis", "z").toString() == "y";
    (y_is_up ? turn_y_up : turn_z_up)->setChecked(true);
    view->setUpAxis(y_is_up);

    auto sensitivity_low = new QAction(T("Low"), nullptr);
    auto sensitivity_medium = new QAction(T("Medium"), nullptr);
    auto sensitivity_high = new QAction(T("High"), nullptr);
    auto sensitivity_menu = new QMenu(T("Rotation sensitivity"));
    sensitivity_menu->addAction(sensitivity_low);
    sensitivity_menu->addAction(sensitivity_medium);
    sensitivity_menu->addAction(sensitivity_high);
    sensitivity_low->setCheckable(true);
    sensitivity_medium->setCheckable(true);
    sensitivity_high->setCheckable(true);
    auto sense_mode = new QActionGroup(sensitivity_menu);
    sense_mode->addAction(sensitivity_low);
    sense_mode->addAction(sensitivity_medium);
    sense_mode->addAction(sensitivity_high);
    connect(sensitivity_low, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->setLowRotSensitivity();
        settings.setValue("rotation-sensitvity", "low");
    });
    connect(sensitivity_medium, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->setMedRotSensitivity();
        settings.setValue("rotation-sensitvity", "medium");
    });
    connect(sensitivity_high, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->setHighRotSensitivity();
        settings.setValue("rotation-sensitvity", "high");
    });
    settings_menu->addMenu(sensitivity_menu);
    QString rotation_setting = settings.value("rotation-sensitvity", "").toString();
    if (rotation_setting == "low")
        sensitivity_low->setChecked(true);
    else if (rotation_setting == "high")
        sensitivity_high->setChecked(true);
    else
        sensitivity_medium->setChecked(true);

    auto cursor_centric = new QAction(T("Cursor"), nullptr);
    auto scene_centric = new QAction(T("Scene"), nullptr);
    auto zoom_menu = new QMenu(T("Zoom center"));
    zoom_menu->addAction(cursor_centric);
    zoom_menu->addAction(scene_centric);
    cursor_centric->setCheckable(true);
    scene_centric->setCheckable(true);
    auto zoom_mode = new QActionGroup(zoom_menu);
    zoom_mode->addAction(cursor_centric);
    zoom_mode->addAction(scene_centric);
    connect(cursor_centric, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->setZoomCursorCentric();
        settings.setValue("zoom-center", "cursor");
    });
    connect(scene_centric, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->setZoomSceneCentric();
        settings.setValue("zoom-center", "scene");
    });
    settings_menu->addMenu(zoom_menu);
    if (settings.value("zoom-center", "").toString() == "scene")
        scene_centric->setChecked(true);
    else
        cursor_centric->setChecked(true);

    {   // Navigation: the default is what it is (Shift + left drag turns, right drag pans, the wheel zooms: it works on a laptop's touchpad, which has no middle button); two more sets
        // of gestures for other hands are an option, and add to it -- nothing the default does stops working
        auto nav_menu = new QMenu(T("Navigation"));
        nav_menu->setToolTipsVisible(true);
        auto nav_group = new QActionGroup(nav_menu);
        auto nav = [=](const QString& name, const QString& tip, const QString& key, int preset) {
            QAction* a = nav_menu->addAction(name);
            a->setCheckable(true);
            a->setToolTip(tip);
            nav_group->addAction(a);
            connect(a, &QAction::toggled, this, [this, key, preset](bool on) {
                if (!on) return;
                view->setNavigationPreset(preset);
                if (!qEnvironmentVariableIsSet("FIELDES_AUTOMATION")) settings.setValue("navigation", key);
            });
            return a;
        };
        QAction* nav_default = nav(T("FielDes (default)"), T("Shift + left drag or the middle button turns the view, right drag pans, the wheel zooms"), "default", View::NAV_DEFAULT);
        QAction* nav_blender = nav(T("Blender style"), T("The default, and Shift + the middle button pans"), "blender", View::NAV_BLENDER);
        QAction* nav_touchpad = nav(T("Touchpad"), T("The default, and Alt + left drag pans (no right or middle button needed)"), "touchpad", View::NAV_TOUCHPAD);
        QAction* nav_left = nav(T("Left drag turns"), T("A drag of the left button on empty space turns the view; Alt + left drag pans.  A click still selects, and Ctrl + drag still draws the rectangle"), "leftturn", View::NAV_LEFT_TURN);
        QAction* nav_custom = nav(T("Custom..."), T("Choose the gesture of each: turning the view, panning it, zooming it"), "custom", View::NAV_CUSTOM);
        nav_custom->setCheckable(true);
        settings_menu->addMenu(nav_menu);
        // The gestures of the custom set: three dropdowns, each a mouse button and the keys held with it
        auto customNavigation = [this](bool apply) {
            const QString saved = settings.value("navigation-custom", "none;none;none").toString();
            const QStringList keys = saved.split(';');
            if (apply)
            {
                view->setNavigation(keys.value(0), keys.value(1), keys.value(2));
                return;
            }
            auto dialog = new QDialog(this);
            dialog->setObjectName("NavigationDialog");
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowTitle(T("Navigation"));
            auto layout = new QFormLayout(dialog);
            const auto gestures = View::navigationGestures();
            QComboBox* boxes[3];
            const QString names[3] = {T("Turn the view"), T("Pan the view"), T("Zoom the view")};
            for (int i = 0; i < 3; ++i)
            {
                boxes[i] = new QComboBox(dialog);
                boxes[i]->setObjectName(QString("NavigationBox%1").arg(i));
                int at = 0;
                for (int k = 0; k < gestures.size(); ++k)
                {
                    boxes[i]->addItem(gestures[k].second, gestures[k].first);
                    if (gestures[k].first == view->navigationName(i)) at = k;
                }
                boxes[i]->setCurrentIndex(at);
                layout->addRow(names[i], boxes[i]);
            }
            auto note = new QLabel(T("A gesture is a drag of a mouse button with the keys held.  What is not chosen stays as it is for everyone: right drag pans, Shift + left drag and the middle button turn, the wheel zooms.  "
                                     "With the left button turning, a click still selects and Ctrl + drag draws the selection rectangle."), dialog);
            note->setWordWrap(true);
            note->setMinimumWidth(380);
            layout->addRow(note);
            auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
            layout->addRow(buttons);
            connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
            connect(buttons, &QDialogButtonBox::accepted, dialog, [this, dialog, boxes] {
                const QString rotate = boxes[0]->currentData().toString(), pan = boxes[1]->currentData().toString(), zoom = boxes[2]->currentData().toString();
                view->setNavigation(rotate, pan, zoom);
                if (!qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
                {
                    settings.setValue("navigation-custom", rotate + ";" + pan + ";" + zoom);
                    settings.setValue("navigation", "custom");
                }
                dialog->accept();
            });
            dialog->open();
        };
        connect(nav_custom, &QAction::triggered, this, [this, nav_custom, customNavigation] {
            // (the radio of the menu says Custom: the dialog chooses the gestures)
            nav_custom->setChecked(true);
            customNavigation(false);
        });
        const QString chosen = settings.value("navigation", "default").toString();
        if (chosen == "custom") { view->setNavigationPreset(View::NAV_CUSTOM); customNavigation(true); }
        (chosen == "blender" ? nav_blender : chosen == "touchpad" ? nav_touchpad : chosen == "leftturn" ? nav_left : chosen == "custom" ? nav_custom : nav_default)->setChecked(true);
    }

    auto tree_action = view_cards->addAction(T("Model tree"));
    tree_action->setCheckable(true);
    Shortcuts::add(tree_action, "view.model-tree", {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T)});
    connect(tree_action, &QAction::toggled, this, [this](bool b) {
        view->scenePanel()->setVisible(b);
        settings.setValue("show-model-tree", b);
    });
    tree_action->setChecked(settings.value("show-model-tree", true).toBool());
    view->scenePanel()->setVisible(tree_action->isChecked());

    {   // Section view / field viewer: a card floating in the viewport
        auto panel = new SectionPanel(view);
        connect(this, &Window::unitsChanged, panel, &SectionPanel::refreshUnits);
        PopOut::attach(panel, T("Section"), "section", closeButtonOf(panel));
        panel->hide();

        connect(panel, &SectionPanel::settingsChanged, view, &View::setSection);
        panel->setModelBoundsProvider([this](QVector3D& lo, QVector3D& hi) {
            return view->meshBounds(lo, hi);
        });
        panel->setCameraDirectionProvider([this]{ return view->towardViewer(); });
        // The field viewer: a card of its own, like the section card, for the field that is selected (a disc, no cut).  The two
        // views are separate: the section view is switched on by the user and cuts models, the field viewer is there while a
        // field is selected; each has its own plane in the viewport, and each card hears only its own plane
        auto fieldPanel = new FieldPanel(view);
        connect(this, &Window::unitsChanged, fieldPanel, &FieldPanel::refreshUnits);
        PopOut::attach(fieldPanel, T("Field viewer"), "field-viewer", closeButtonOf(fieldPanel));
        fieldPanel->hide();
        connect(fieldPanel, &FieldPanel::settingsChanged, view, &View::setFieldView);
        connect(fieldPanel, &FieldPanel::rangeSet, view, [this](QString key, float lo, float hi) { view->setFieldRange(key, lo, hi, false); });
        connect(fieldPanel, &FieldPanel::rangeAuto, view, [this](QString key) { view->setFieldRange(key, 0, 0, true); });
        connect(panel, &SectionPanel::colourRangeSet, view, [this](float lo, float hi) { view->setSliceColourRange(lo, hi, false); });
        connect(panel, &SectionPanel::colourRangeAuto, view, [this]() { view->setSliceColourRange(0, 0, true); });
        connect(view, &View::fieldMoved, fieldPanel, &FieldPanel::setCentre);
        connect(view, &View::sliceReady, panel, &SectionPanel::setSlice);
        connect(view, &View::fieldSliceReady, fieldPanel, &FieldPanel::setSlice);
        connect(view, &View::boundsChanged, panel, &SectionPanel::setBounds);
        connect(view, &View::sectionOffsetDragged, panel, &SectionPanel::setOffset);
        connect(view, &View::sectionReadout, panel, &SectionPanel::setReadout);
        connect(view, &View::fieldReadout, fieldPanel, &FieldPanel::setReadout);
        connect(view, &View::sectionCutsElements, panel, &SectionPanel::setWholeElementsAvailable);
        if (automated)
        {
            connect(view, &View::sectionReadout, this, [](QString t) {
                std::cerr << "automation: readout '" << t.toStdString() << "'" << std::endl;
            });
            connect(view, &View::fieldReadout, this, [](QString t) {
                std::cerr << "automation: field readout '" << t.toStdString() << "'" << std::endl;
            });
        }

        auto section_action = view_shown->addAction(T("Section view"));
        section_action->setCheckable(true);
        m_sectionToggle = section_action;
        // (Shift+X, like the work plane's keys: a single key with Shift, so it acts while the viewport -- or the model tree on it -- has the keyboard, and
        // never types over the editor)
        Shortcuts::add(section_action, "view.section", {QKeySequence(Qt::SHIFT | Qt::Key_X)});
        section_action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(section_action);
        // Every field has an icon in the scene (with its name over it) while it is shown, and a viewer -- a disc of the field, with a radius,
        // that can be taken anywhere -- while it is selected: in the model tree or by clicking its icon.  The card edits the viewer of the field it is
        // about; with several fields open a menu in it chooses.  It closes when no field is open.  The section card is not touched
        auto syncCard = [=] {
            const QStringList keys = view->openFieldKeys();
            view->scenePanel()->setOpenFieldKeys(keys);         // (the points the open fields are made of show their gizmos: that is how a field is controlled)
            if (keys.isEmpty())
            {
                fieldPanel->hide();
                return;
            }
            QStringList names;
            for (const QString& k : keys) names << (k.startsWith("line:") ? T("field at line %1").arg(k.mid(5)) : k);
            const QString active = keys.contains(view->activeField()) ? view->activeField() : keys.first();
            fieldPanel->setFields(keys, names, std::max(0, int(keys.indexOf(active))));
            FieldViewSettings s;
            QVector3D lo, hi;
            if (view->fieldViewer(active, s, lo, hi)) fieldPanel->setViewer(active, s, lo, hi);
            fieldPanel->show();
            fieldPanel->raise();
        };
        connect(view, &View::fieldViewersChanged, this, syncCard);
        connect(view->scenePanel(), &ScenePanel::fieldsSelected, view, &View::openFieldsAlso);
        connect(view, &View::fieldIconClicked, this, [=](QString key, bool ctrl) {
            // (the icon of a field that is open closes its viewer; the icon of one that is not selects the field in the tree and opens it -- Ctrl+click adds it to the selection)
            if (view->openFieldKeys().contains(key)) view->closeField(key);
            else
            {
                view->scenePanel()->selectFieldKey(key, ctrl);
                view->openFieldsAlso(QStringList{key});
            }
            view->setFocus(Qt::MouseFocusReason);
        });
        connect(fieldPanel, &FieldPanel::fieldChosen, view, &View::setActiveField);
        connect(editor, &Editor::fieldSources, view, &View::setFieldSources);
        connect(section_action, &QAction::toggled, this, [=](bool on) {
            if (on)
            {
                const auto& s = view->renderSettings();
                panel->setBounds(s.min, s.max);
                panel->show();
                panel->raise();
            }
            panel->setEnabledSection(on);
            if (!on) panel->hide();
        });
        connect(panel, &SectionPanel::closeRequested, section_action, [=]{
            section_action->setChecked(false);
        });
    }

    {   // The work plane: a plane to put points in, with a grid.  Single keys like the standard views: they act while the viewport has the keyboard
        auto panel = new WorkPlanePanel(view);
        PopOut::attach(panel, T("Work plane"), "work-plane", closeButtonOf(panel));
        panel->hide();
        auto openAction = view_plane->addAction(T("Work plane"));
        openAction->setCheckable(true);
        openAction->setToolTip(T("Open the work plane view: a plane with a grid, that new points and the points you drag go on"));
        auto newAction = view_plane->addAction(T("New work plane"));
        newAction->setToolTip(T("A new plane: the plane of the selected 2D shape or surface (of a bent surface: the plane most of it faces), or parallel to the view through the origin; its view is opened"));
        auto faceAction = view_plane->addAction(T("Face work plane"));
        faceAction->setToolTip(T("Turn the camera to look straight at the work plane"));
        Shortcuts::add(openAction, "view.workplane", {QKeySequence(Qt::SHIFT | Qt::Key_W)});
        Shortcuts::add(newAction, "view.workplane-new", {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_W)});
        Shortcuts::add(faceAction, "view.workplane-face", {QKeySequence(Qt::Key_W)});
        // The nothing mode of the work plane view -- things are selected, moved, turned and scaled as usual, nothing is put down -- is a right click in the viewport while
        // a kind of drawing is on (View::mouseReleaseEvent); this entry is the same by the menu.  It is there only while the view is open
        auto selectAction = view_plane->addAction(T("Select only"));
        selectAction->setToolTip(T("Leave the drawing: clicks select, move, turn and scale things as usual (a right click in the viewport does it too)"));
        selectAction->setEnabled(false);
        Shortcuts::add(selectAction, "view.workplane-select", {});
        // (Ctrl+Shift+W is the window's: it types nothing, so it needs no focus in the viewport -- when FielDes opens the keyboard is in the script editor, and a shortcut that
        // only acted in the viewport did nothing until the viewport had been clicked.  The single keys stay the viewport's: in the editor they are letters)
        newAction->setShortcutContext(Qt::WindowShortcut);
        for (QAction* a : {openAction, faceAction, selectAction})
        {
            a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            view->addAction(a);
        }
        connect(openAction, &QAction::toggled, this, [=](bool on) { view->setWorkPlaneOpen(on); });
        connect(newAction, &QAction::triggered, this, [=] { view->newWorkPlane(); view->setFocus(Qt::OtherFocusReason); });      // (the keyboard goes to the viewport: the keys of the drawing work at once)
        connect(faceAction, &QAction::triggered, this, [=] { view->faceWorkPlane(); });
        connect(selectAction, &QAction::triggered, this, [=] { view->setWorkPlaneMode(0); });
        // (the view says what the plane is: the menu entry, the card and the scene follow it, whoever changed it)
        connect(view, &View::workPlaneStateChanged, this, [=](WorkPlane plane, float step) {
            {
                QSignalBlocker block(openAction);
                openAction->setChecked(plane.open);
            }
            selectAction->setEnabled(plane.open);
            panel->setPlane(plane, step);
            panel->setVisible(plane.open);
            if (plane.open) panel->raise();
        });
        connect(view, &View::workPlaneReadout, panel, &WorkPlanePanel::setReadout);
        connect(this, &Window::unitsChanged, panel, &WorkPlanePanel::refreshUnits);
        connect(this, &Window::unitsChanged, view, [this] { view->unitsChanged(); });
        // Turning the view leaves the work plane view (the plane is parallel to the view it was opened in): the status bar says so and how to come back, with the keys as they are bound now
        connect(view, &View::workPlaneTurnedAway, this, [=] {
            const auto keyOf = [](const QString& id) {
                for (const auto& e : Shortcuts::entries())
                    if (e.id == id && e.action && !e.action->shortcuts().isEmpty()) return e.action->shortcuts().first().toString(QKeySequence::NativeText);
                return QString();
            };
            const QString open = keyOf("view.workplane"), face = keyOf("view.workplane-face");
            statusBar()->showMessage(open.isEmpty()
                ? T("Turning the view left the work plane view. View ▸ Work plane opens it again.")
                : face.isEmpty()
                    ? T("Turning the view left the work plane view. %1 opens it again.").arg(open)
                    : T("Turning the view left the work plane view. %1 opens it again, and %2 turns the view to look straight at the plane.").arg(open, face), 10000);
        });
        connect(view, &View::workPlaneChanged, view->scenePanel(), &ScenePanel::setWorkPlane);
        connect(panel, &WorkPlanePanel::optionsChanged, view, &View::setWorkPlaneOptions);
        connect(panel, &WorkPlanePanel::modeChanged, view, &View::setWorkPlaneMode);
        connect(view, &View::placementFinished, view->scenePanel(), &ScenePanel::createPlaced);
        connect(panel, &WorkPlanePanel::offsetChanged, view, &View::setWorkPlaneOffset);
        connect(panel, &WorkPlanePanel::faceRequested, view, &View::faceWorkPlane);
        connect(panel, &WorkPlanePanel::fromViewRequested, view, &View::workPlaneFromView);
        connect(panel, &WorkPlanePanel::newRequested, view, &View::newWorkPlane);
        connect(panel, &WorkPlanePanel::closeRequested, this, [=] { view->setWorkPlaneOpen(false); });
    }

    {   // The snapping mode: a grid of the whole space that everything that is moved goes to, and a step for every turn.  Tab, a single key like the work plane's: it acts while the viewport
        // has the keyboard (in the script editor Tab indents).  The work plane view switches it off while it is open and back on when it is left (View::syncSnapWithWorkPlane)
        auto panel = new GridPanel(view);
        PopOut::attach(panel, T("Snapping"), "snapping", closeButtonOf(panel));
        panel->hide();
        auto snapAction = view_plane->addAction(T("Snapping"));
        snapAction->setCheckable(true);
        snapAction->setToolTip(T("Snap everything you move to a grid and every turn to a step of angle; a card sets them (Tab with the viewport in front; hold Alt to move freely)"));
        Shortcuts::add(snapAction, "view.snapping", {QKeySequence(Qt::Key_Tab)});
        // (only while the viewport itself has the keyboard, not its cards: Tab moves from box to box in them)
        snapAction->setShortcutContext(Qt::WidgetShortcut);
        view->addAction(snapAction);
        // (what the card says is kept: the grid, the step of the turn and the viewing distance of the lattice are the same the next time FielDes opens)
        view->setSnapOptions(settings.value("snap/show", true).toBool(), settings.value("snap/spacing", 0.0).toFloat(), settings.value("snap/angle", 5.0).toFloat(),
                             settings.value("snap/distance2", 135).toInt(), settings.value("snap/points", true).toBool(), settings.value("snap/handles", true).toBool());      // (distance2: the viewing distance that reaches farther back than the first, 115 %, did -- a number of the first kind is not read)
        connect(snapAction, &QAction::toggled, this, [=](bool on) { view->setSnapMode(on); });
        connect(view, &View::snapChanged, this, [=] {
            const SnapGrid grid = view->snapGrid();
            {
                QSignalBlocker block(snapAction);
                snapAction->setChecked(grid.on);
            }
            panel->setGrid(grid, view->snapStep(), false);
            panel->setVisible(grid.on);
            if (grid.on) panel->raise();
        });
        connect(panel, &GridPanel::optionsChanged, this, [=](bool show, float spacing, float angle, int distance, bool snapPoints, bool snapHandles) {
            settings.setValue("snap/show", show);
            settings.setValue("snap/spacing", double(spacing));
            settings.setValue("snap/angle", double(angle));
            settings.setValue("snap/distance2", distance);
            settings.setValue("snap/points", snapPoints);
            settings.setValue("snap/handles", snapHandles);
            view->setSnapOptions(show, spacing, angle, distance, snapPoints, snapHandles);
        });
        connect(panel, &GridPanel::closeRequested, this, [=] { view->setSnapMode(false); });
        connect(this, &Window::unitsChanged, panel, &GridPanel::refreshUnits);
    }

    {   // The symmetry: a model of the script (`mirror = symmetry_planes(...)`) that is selected in the model tree; what is made while it is in use is made at its images too.
        // Shift+S, a single key like the work plane's: it acts while the viewport has the keyboard (in the script editor it is a letter)
        auto panel = new SymmetryPanel(view);
        PopOut::attach(panel, T("Symmetry"), "symmetry", closeButtonOf(panel));
        panel->hide();
        auto symAction = view_plane->addAction(T("Symmetry"));
        symAction->setToolTip(T("Use the symmetry that is selected, or stop: what you make is made at its images across the planes too, and the images follow it.  With a shape made of points "
                                "selected (a profile, a line, a morph body) the points that already have an exact mirror partner are linked to it; any other model that is selected is added to the symmetry (its images are made).  With no symmetry in the script one is made"));
        Shortcuts::add(symAction, "view.symmetry", {QKeySequence(Qt::SHIFT | Qt::Key_S)});
        symAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(symAction);
        // (with a shape made of points selected and a symmetry in the script, Shift+S links the points that have an exact mirror partner to it; with nothing to link it is the symmetry in use or not)
        connect(symAction, &QAction::triggered, this, [=] {
            if (view->symmetryExists() && view->scenePanel()->linkSymmetryToSelection()) return;
            view->toggleSymmetry();
        });
        // (a new symmetry where the cursor is: the window's own shortcut, like the new work plane's -- it types nothing, so it needs no focus in the viewport)
        auto newSymAction = view_plane->addAction(T("New symmetry"));
        newSymAction->setToolTip(T("Make a new symmetry at the cursor and use it: what you make is made at its images too"));
        Shortcuts::add(newSymAction, "view.symmetry-new", {QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S)});
        newSymAction->setShortcutContext(Qt::WindowShortcut);
        connect(newSymAction, &QAction::triggered, this, [=] { view->newSymmetryAtCursor(); view->setFocus(Qt::OtherFocusReason); });
        auto scene = view->scenePanel();
        connect(scene, &ScenePanel::activeSymmetryChanged, view, [=](QList<int> lines, bool chosen, QString) { view->setActiveSymmetry(lines, chosen); });
        connect(view, &View::symmetryChanged, scene, &ScenePanel::setSymmetry);
        connect(view, &View::symmetryCard, panel, [=](Symmetry s, int images, bool exists, bool inUse) {
            panel->setSymmetry(s, images, exists, inUse, scene->activeSymmetryName());
        });
        connect(view, &View::symmetryCreateRequested, scene, &ScenePanel::createSymmetry);
        connect(view, &View::symmetryArguments, scene, &ScenePanel::setSymmetryArguments);
        connect(view, &View::symmetryNotice, scene, &ScenePanel::showNotice);
        connect(panel, &SymmetryPanel::useChanged, view, &View::setSymmetryInUse);
        connect(panel, &SymmetryPanel::kindChanged, view, &View::setSymmetryKind);
        connect(panel, &SymmetryPanel::countChanged, view, &View::setSymmetryCount);
        connect(panel, &SymmetryPanel::axisRequested, view, &View::setSymmetryAxis);
        connect(panel, &SymmetryPanel::angleChanged, view, &View::setSymmetryAngle);
        connect(panel, &SymmetryPanel::centreChanged, view, &View::setSymmetryCentre);
        connect(panel, &SymmetryPanel::centreRequested, view, &View::setSymmetryCentreFrom);
        connect(panel, &SymmetryPanel::closeRequested, this, [=] { view->setSymmetryInUse(false); });
    }

    {   // Standard views; single keys, so they only act while the viewport
        // has keyboard focus (click it first) and never eat typing
        auto std_menu = view_camera->addMenu(T("Standard views"));
        const int KP = int(Qt::KeypadModifier);
        struct V { const char* id; QString name; int which; QList<QKeySequence> keys; };
        const QList<V> views = {
            {"view.std-front",  T("Front"),     View::VIEW_FRONT,  {QKeySequence(Qt::Key_1), QKeySequence(KP | Qt::Key_1)}},
            {"view.std-back",   T("Rear"),      View::VIEW_BACK,   {QKeySequence(Qt::CTRL | Qt::Key_1), QKeySequence(Qt::CTRL | KP | Qt::Key_1)}},
            {"view.std-right",  T("Right"),     View::VIEW_RIGHT,  {QKeySequence(Qt::Key_3), QKeySequence(KP | Qt::Key_3)}},
            {"view.std-left",   T("Left"),      View::VIEW_LEFT,   {QKeySequence(Qt::CTRL | Qt::Key_3), QKeySequence(Qt::CTRL | KP | Qt::Key_3)}},
            {"view.std-top",    T("Top"),       View::VIEW_TOP,    {QKeySequence(Qt::Key_7), QKeySequence(KP | Qt::Key_7)}},
            {"view.std-bottom", T("Bottom"),    View::VIEW_BOTTOM, {QKeySequence(Qt::CTRL | Qt::Key_7), QKeySequence(Qt::CTRL | KP | Qt::Key_7)}},
            {"view.std-iso",    T("Isometric"), View::VIEW_ISO,    {QKeySequence(Qt::Key_0), QKeySequence(KP | Qt::Key_0)}},
        };
        for (const auto& v : views)
        {
            auto a = std_menu->addAction(v.name);
            Shortcuts::add(a, v.id, v.keys);
            a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            view->addAction(a);
            const int which = v.which;
            connect(a, &QAction::triggered, view, [=]{ view->standardView(which); });
        }
    }

    {   // How the selected models are edited by dragging: single keys, active while the viewport (or the
        // model tree) has the keyboard focus, so they never eat typing.  E goes round when the gizmo is shown (click,
        // never, always); R locks or unlocks, a switch of its own that leaves the gizmo mode alone
        auto mode_menu = view_selected->addMenu(T("Edit mode"));
        struct E { const char* id; QString name; const char* mode; Qt::Key key; QString tip; };
        const QList<E> modes = {
            {"view.edit-toggle",  T("Gizmo mode"), "toggle", Qt::Key_E, T("Gizmo: click / never / always")},
            {"view.edit-lock",    T("Lock"),          "lock",    Qt::Key_R, T("Lock / unlock")},
            {"view.visible",      T("Visibility"),            "visible", Qt::Key_V, T("Show / hide")},
            {"view.cache",        T("Render cache"),  "cache",   Qt::Key_C, T("Render cache on / off")},
        };
        for (const auto& m : modes)
        {
            auto a = mode_menu->addAction(m.name);
            a->setToolTip(m.tip);
            mode_menu->setToolTipsVisible(true);
            Shortcuts::add(a, m.id, {QKeySequence(m.key)});
            a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            view->addAction(a);
            const QString mode = m.mode;
            auto scene = view->scenePanel();
            // (E goes round the three kinds of what is put down while the work plane view is open: a click there is not a gizmo's)
            if (mode == "toggle") connect(a, &QAction::triggered, scene, [=]{
                if (view->workPlane().open) view->cycleWorkPlaneMode();
                else scene->toggleSelectedEdit();
            });
            else if (mode == "lock") connect(a, &QAction::triggered, scene, [=]{ scene->toggleSelectedLock(); });
            else if (mode == "visible") connect(a, &QAction::triggered, scene, [=]{ scene->toggleSelectedVisible(); });
            else if (mode == "cache") connect(a, &QAction::triggered, scene, [=]{ scene->toggleSelectedCache(); });
        }
    }

    {   // Isolation: a single key like the edit modes, so it never eats typing in the editor
        auto isolate = view_selected->addAction(T("Isolate"));
        isolate->setToolTip(T("Isolate the selected model"));
        Shortcuts::add(isolate, "view.isolate", {QKeySequence(Qt::Key_I)});
        isolate->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(isolate);
        auto scene = view->scenePanel();
        connect(isolate, &QAction::triggered, scene, &ScenePanel::toggleIsolation);
    }

    {   // O: the point that is selected with a model becomes its origin, a single key like the others (the viewport or the model tree has the focus, so it never eats typing)
        auto origin = view_selected->addAction(T("Set origin"));
        origin->setToolTip(T("Select a model and a point and press O: the point becomes the origin of the model -- the point it turns and scales about, where its gizmo is -- and the model stays where it is"));
        Shortcuts::add(origin, "view.origin", {QKeySequence(Qt::Key_O)});
        origin->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(origin);
        auto scene = view->scenePanel();
        connect(origin, &QAction::triggered, scene, &ScenePanel::setOriginFromSelection);
    }

    {   // Delete: D and the Delete key, single keys like the others (the viewport or the model tree has the focus, so they never eat typing)
        auto del = view_selected->addAction(T("Delete"));
        del->setToolTip(T("Delete the selected models"));
        Shortcuts::add(del, "view.delete", {QKeySequence(Qt::Key_D), QKeySequence(Qt::Key_Delete)});
        del->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(del);
        auto scene = view->scenePanel();
        connect(del, &QAction::triggered, scene, &ScenePanel::deleteSelected);
    }

    {   // Ctrl+E: the selected 2D shape is pulled into a solid (the menus' Extruding > extrude).  A key of the viewport and the model tree only, so it never eats typing in the editor
        auto extrude = view_selected->addAction(T("Extrude"));
        extrude->setToolTip(T("Extrude the selected 2D shape"));
        Shortcuts::add(extrude, "view.extrude", {QKeySequence(Qt::CTRL | Qt::Key_E)});
        extrude->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(extrude);
        auto scene = view->scenePanel();
        connect(extrude, &QAction::triggered, scene, &ScenePanel::extrudeSelected);
    }

    {   // Shift+D: a copy of each selected model, its statements written again under it with free names (Ctrl+D is the LINKED copy, `instance`).  A key of the
        // viewport and the model tree only, so it never eats typing in the editor
        auto dup = view_selected->addAction(T("Duplicate"));
        dup->setToolTip(T("Copy the selected models under themselves"));
        Shortcuts::add(dup, "view.duplicate-models", {QKeySequence(Qt::SHIFT | Qt::Key_D)});
        dup->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(dup);
        auto scene = view->scenePanel();
        connect(dup, &QAction::triggered, scene, &ScenePanel::duplicateSelected);
    }

    {   // S: snaps the first body onto the second by the faces, edges and points that are selected on them.  A key of the viewport and the model tree only, so it never eats typing in the editor
        auto snapAction = view_selected->addAction(T("Snap"));
        snapAction->setToolTip(T("Snap: put the first body onto the second by the selected faces, edges and points"));
        Shortcuts::add(snapAction, "view.snap", {QKeySequence(Qt::Key_S)});
        snapAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(snapAction);
        auto scene = view->scenePanel();
        connect(snapAction, &QAction::triggered, scene, &ScenePanel::snapSelected);
    }

    {   // Copy and paste of models: Ctrl+C and Ctrl+V with the viewport or the model tree focused (a text field of the
        // tree keeps its own copy and paste)
        auto scene = view->scenePanel();
        auto copy = view_selected->addAction(T("Copy"));
        copy->setToolTip(T("Copy the selected models"));
        Shortcuts::add(copy, "view.copy-models", {QKeySequence(Qt::CTRL | Qt::Key_C)});
        copy->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(copy);
        connect(copy, &QAction::triggered, scene, [scene] {
            if (auto field = qobject_cast<QLineEdit*>(QApplication::focusWidget())) field->copy();
            else scene->copySelected();
        });
        auto paste = view_selected->addAction(T("Paste"));
        paste->setToolTip(T("Paste the copied models"));
        Shortcuts::add(paste, "view.paste-models", {QKeySequence(Qt::CTRL | Qt::Key_V)});
        paste->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(paste);
        connect(paste, &QAction::triggered, scene, [scene] {
            if (auto field = qobject_cast<QLineEdit*>(QApplication::focusWidget())) field->paste();
            else scene->pasteModels();
        });
    }

    auto frame_all = view_camera->addAction(T("Frame all shapes"));
    Shortcuts::add(frame_all, "view.frame-all", {QKeySequence(Qt::Key_Home)});
    connect(frame_all, &QAction::triggered, view, &View::frameAll);

    auto zoom_to_action = new QAction(T("Zoom to bounds"), nullptr);
    view_camera->addAction(zoom_to_action);
    Shortcuts::add(zoom_to_action, "view.zoom-to-bounds", {});
    connect(zoom_to_action, &QAction::triggered, view, &View::zoomTo);

    // How the viewport meshes (the render options): the last part of the View menu
    view_menu->addSeparator();
    auto dc_meshing = new QAction(T("Dual contouring"), nullptr);
    auto iso_meshing = new QAction(T("Iso-simplex"), nullptr);
    auto hybrid_meshing = new QAction(T("Hybrid"), nullptr);
    auto meshing_menu = new QMenu(T("Meshing algorithm"));
    auto meshing_mode = new QActionGroup(meshing_menu);
    view_menu->addMenu(meshing_menu);

    for (auto& m : { dc_meshing, iso_meshing, hybrid_meshing }) {
        meshing_menu->addAction(m);
        meshing_mode->addAction(m);
        m->setCheckable(true);
    }
    connect(dc_meshing, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->toDCMeshing();
        settings.setValue("meshing-algorithm", "dual-contouring");
    });
    connect(iso_meshing, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->toIsoMeshing();
        settings.setValue("meshing-algorithm", "iso-simplex");
    });
    connect(hybrid_meshing, &QAction::toggled, [this](bool b) {
        if (!b) return;
        view->toHybridMeshing();
        settings.setValue("meshing-algorithm", "hybrid");
    });
    QString algorithm_setting = settings.value("meshing-algorithm", "").toString();
    if (algorithm_setting == "iso-simplex")
        iso_meshing->setChecked(true);
    else if (algorithm_setting == "hybrid")
        hybrid_meshing->setChecked(true);
    else
        dc_meshing->setChecked(true);

    // The render cache (the model tree's cache button keeps a shape's mesh): everything it kept
    settings_menu->addSeparator();
    auto clear_cache = settings_menu->addAction(T("Clear caches"));
    clear_cache->setToolTip(T("Delete every mesh the render cache kept, every field the field cache kept and every solved problem the result cache kept (they are made again "
                            "the next time they are needed, and kept again; the ones that come with the program stay)"));
    connect(clear_cache, &QAction::triggered, this, [this]{
        editor->wipeCaches();              // (the Python library's memory too: it asks the window for the disk by cachesWipeRequested)
    });
    connect(editor, &Editor::cachesWipeRequested, this, [this]{ clearCaches(true); });
    connect(editor, &Editor::restartRequested, this, &Window::runAgainAfresh);

    // The messages that were hidden with "Do not show this again" come back
    settings_menu->addSeparator();
    auto show_messages = settings_menu->addAction(T("Reset messages"));
    show_messages->setToolTip(T("The messages you turned off with \"Do not show this message again\" are shown again"));
    connect(show_messages, &QAction::triggered, this, [this]{
        QSettings().remove("hidden-messages");
        statusBar()->showMessage(T("Hidden messages will be shown again"), 6000);
    });

    // The language of the program's own words: the language of the computer, or one of those it has translations of.  It is read when the
    // program starts, so a change comes with a restart (offered at once)
    settings_menu->addSeparator();
    {
        auto language_menu = settings_menu->addMenu(T("Language"));
        auto group = new QActionGroup(language_menu);
        const QString chosen = i18n::chosen();
        auto add = [&](const QString& code, const QString& label) {
            auto a = language_menu->addAction(label);
            a->setObjectName("language_" + code);
            a->setCheckable(true);
            a->setChecked(chosen == code);
            group->addAction(a);
            connect(a, &QAction::triggered, this, [this, code] {
                if (code == i18n::chosen()) return;
                i18n::setChosen(code);
                if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION")) return;
                QMessageBox m(this);
                m.setIcon(QMessageBox::Information);
                m.setText(T("The language changes when FielDes is started again."));
                auto now = m.addButton(T("Restart now"), QMessageBox::AcceptRole);
                m.addButton(T("Later"), QMessageBox::RejectRole);
                m.exec();
                if (m.clickedButton() == static_cast<QAbstractButton*>(now) && close())
                    QProcess::startDetached(QCoreApplication::applicationFilePath(), filename.isEmpty() ? QStringList() : QStringList{filename});
            });
        };
        add("system", T("System language"));
        language_menu->addSeparator();
        for (const auto& l : i18n::languages()) add(l.code, l.name);
    }

    // Primitives menu: which shapes the Primitives menus offer, and the primitives of the user's own (kept in a file of theirs, there in every script)
    {
        auto primitives_menu = menuBar()->addMenu(T("&Primitives"));
        auto manage_action = primitives_menu->addAction(T("Manage primitives..."));
        manage_action->setToolTip(T("Choose which shapes are primitives, and add the selected model to them"));
        connect(manage_action, &QAction::triggered, this, [this] { openPrimitivesDialog(); });
    }

    menuBar()->addMenu(settings_menu);

    // Help menu
    auto help_menu = menuBar()->addMenu(T("Help"));
    auto guide_action = help_menu->addAction(T("FielDes guide"));
    Shortcuts::add(guide_action, "help.guide", {QKeySequence(Qt::SHIFT | Qt::Key_F1)});
    connect(guide_action, &QAction::triggered, this, [this]{
        auto d = new QDialog(this);
        d->setObjectName("FielDesGuide");
        d->setAttribute(Qt::WA_DeleteOnClose);
        d->setWindowTitle(T("FielDes guide"));
        auto text = new QTextBrowser;
        text->setOpenExternalLinks(linksOpenOutside());
        text->setHtml(guideHtml());
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::close);
        auto layout = new QVBoxLayout(d);
        layout->addWidget(text);
        layout->addWidget(buttons);
        d->resize(760, 720);
        d->show();
    });
    help_menu->addSeparator();
    connect(help_menu->addAction(T("About")), &QAction::triggered,
            this, &Window::onAbout);
    connect(help_menu->addAction(T("Report a bug...")), &QAction::triggered,
            this, &Window::onReportBug);
    connect(help_menu->addAction(T("Guided tour")), &QAction::triggered, this, [this]{ if (tour) tour->start(); });
    auto ref_action = help_menu->addAction(T("Shape reference"));
    Shortcuts::add(ref_action, "help.shape-reference", {QKeySequence(Qt::Key_F1)});
    connect(ref_action, &QAction::triggered, editor, &Editor::onShowDocs);
    auto validation_action = help_menu->addAction(T("Validation and accuracy"));
    validation_action->setToolTip(T("What every kind of analysis was checked against, and the accuracy that was found"));
    Shortcuts::add(validation_action, "help.validation", {});
    connect(validation_action, &QAction::triggered, this, [this] { openValidation(); });

    {   // The top dock: New (a plus), Open and Import as large icons at the very left, then the menus
        auto holder = new QWidget;
        holder->setObjectName("TopIcons");
        auto row = new QHBoxLayout(holder);
        row->setContentsMargins(6, 0, 6, 0);
        row->setSpacing(2);
        auto add = [&](QAction* target, const QIcon& icon, const QString& what, bool imports, bool recent = true) {
            auto b = new QToolButton;
            b->setObjectName("TopButton");
            b->setIcon(icon);
            b->setIconSize(QSize(23, 23));
            b->setFixedSize(30, 30);
            b->setAutoRaise(true);
            b->setCursor(Qt::PointingHandCursor);
            // (the tip names the key, and follows it when the key is rebound)
            auto tip = [=]{
                const QString k = target->shortcut().toString(QKeySequence::NativeText);
                b->setToolTip(k.isEmpty() ? what : what + "  (" + k + ")");
            };
            tip();
            connect(target, &QAction::changed, b, tip);
            connect(b, &QToolButton::clicked, target, &QAction::trigger);
            row->addWidget(b);
            if (!recent)
            {
                // (a plus has no list of files behind it, so no arrow: the room the arrow takes is left empty, 14 wide plus
                //  the gap either side of it, so the icons after it are spaced like the ones after Open)
                row->addSpacing(14 + row->spacing() + 4);
                return;
            }
            // A small arrow beside it: the files opened (imported) lately, to choose one
            auto arrow = new QToolButton;
            arrow->setObjectName("TopArrow");
            arrow->setIcon(Icons::dropArrow());
            arrow->setIconSize(QSize(11, 11));
            arrow->setFixedSize(14, 30);
            arrow->setAutoRaise(true);
            arrow->setCursor(Qt::PointingHandCursor);
            arrow->setToolTip(imports ? T("Recently imported models") : T("Recently opened scripts"));
            connect(arrow, &QToolButton::clicked, this, [=]{ showRecent(arrow, imports); });
            row->addWidget(arrow);
            row->addSpacing(imports ? 0 : 4);
        };
        add(new_action, Icons::newFile(), T("New script"), false, false);
        add(open_action, Icons::open(), T("Open a script"), false);
        add(import_action, Icons::importFile(), T("Import a model"), true);
        auto line = new QFrame;
        line->setObjectName("TopDivider");
        line->setFrameShape(QFrame::VLine);
        line->setFixedHeight(18);
        row->addSpacing(4);
        row->addWidget(line);
        menuBar()->setCornerWidget(holder, Qt::TopLeftCorner);
    }

    // Link up the editor and the view
    connect(editor, &Editor::shapes, view, [this](QList<Shape*> shapes) { view->setShapes(shapes); });
    connect(editor, &Editor::partialShapes, view, &View::setShapes);
    connect(editor, &Editor::linesHidden, view, &View::dropLines);
    connect(view, &View::varsDragged, editor, &Editor::setVarValues);

    // Model tree: every action is an edit of the script
    {
        auto scene = view->scenePanel();
        // (a model dragged out of the render region grows it as it is dragged: the region is written into the script when the drag ends, with the numbers of the drag)
        connect(view, &View::regionGrown, scene, &ScenePanel::growRegionTo);
        // (a model was imported and its region grown into the script: the camera is framed on the grown region, not on the one the run of the import had)
        connect(scene, &ScenePanel::frameRegionNext, view, &View::zoomOnNextSettings);
        connect(scene, &ScenePanel::regionFitted, view, &View::setFittedRegion);
        scene->setScriptSource([this]{ return editor->getScript(); });
        scene->setDrawnMiddle([this](const std::function<bool(int)>& owns, QVector3D& out) { return view->drawnMiddle(owns, out); });
        // (the statement that makes a shape's surfaces draggable is written by the interpreter, which has the shape)
        scene->setHandlesSource([this](const QString& var, QString* error) {
            return editor->callSupport("handles_text", var, error);
        });
        connect(editor, &Editor::sceneChanged, scene, &ScenePanel::setScene);
        connect(editor, &Editor::documentReplaced, scene, &ScenePanel::clearScene);
        connect(editor, &Editor::scriptLoaded, scene, &ScenePanel::showCached);
        // (what is collapsed in the tree is kept for the file, and tied to the code editor's folds in both directions)
        scene->setFileKeySource([this]{ return editor->foldKey(); });
        scene->setWritingSource([this](int line0){ return editor->writingIn(line0); });
        connect(scene, &ScenePanel::foldRequested, editor, &Editor::setFold);
        connect(editor, &Editor::foldToggled, scene, &ScenePanel::editorFolded);
        connect(editor, &Editor::sceneChanged, this, &Window::onSceneChanged);

        // An error in the script, shown where the work is (a banner and a frame in the viewport, the model tree's card) -- not at
        // once: a line that is being typed is wrong for a while, and a banner at every key would be noise.  It appears when the
        // script has been wrong for a moment with nothing typed, goes the moment the script runs well, and while it is there
        // the message follows the script
        {
            struct ErrorState { QString text; int line = -1; bool shown = false; };
            auto error = std::make_shared<ErrorState>();
            auto delay = new QTimer(this);
            delay->setSingleShot(true);
            delay->setInterval(1300);
            // (the viewport, its model tree and the timer are held by guards: at exit the window's children are destroyed in the order they were made, the viewport and its tree before the editor, and the
            // editor's document still sends changes of its text while its syntax highlighter lets go of it -- the lambdas below then told a viewport and a tree that were gone "no error": a write into freed
            // memory, and a corrupted heap -- exit code 0xC0000374 -- every time the window was closed with an error in the script)
            QPointer<View> viewGuard(view);
            QPointer<ScenePanel> sceneGuard(scene);
            QPointer<QTimer> delayGuard(delay);
            auto show = [=](bool on) {
                if (!viewGuard || !sceneGuard) return;
                error->shown = on;
                viewGuard->setError(on ? error->text : QString(), on ? error->line : -1);
                sceneGuard->setError(on ? error->text : QString(), on ? error->line : -1);
            };
            connect(delay, &QTimer::timeout, this, [=] { if (!error->text.isEmpty()) show(true); });
            connect(editor, &Editor::scriptErrorChanged, this, [=](QString text, int line0) {
                if (!viewGuard || !sceneGuard || !delayGuard) return;
                error->text = text;
                error->line = line0;
                if (text.isEmpty())
                {
                    delayGuard->stop();
                    if (error->shown) show(false);
                    else { viewGuard->setError(QString(), -1); sceneGuard->setError(QString(), -1); }
                }
                else if (error->shown) show(true);          // (it is there: the message follows the script)
                else delayGuard->start();
            });
            connect(editor->scriptWidget(), &QPlainTextEdit::textChanged, this, [=] {
                if (!viewGuard || !sceneGuard || !delayGuard) return;
                // (the error is about the text that was run: an edit makes it old -- it goes now, and what the run of the new text finds
                // out comes after the moment of quiet.  Not kept on screen through a run that takes a minute)
                if (error->shown || !error->text.isEmpty())
                {
                    delayGuard->stop();
                    error->text.clear();
                    error->line = -1;
                    if (error->shown)
                    {
                        error->shown = false;
                        viewGuard->setError(QString(), -1);
                        sceneGuard->setError(QString(), -1);
                    }
                }
            });
            connect(view, &View::errorClicked, this, [=](int line0) { if (line0 >= 0) editor->goToLine(line0); });
        }
        connect(scene, &ScenePanel::goToLine, editor, &Editor::goToLine);
        // The insertion point of the tree and the text cursor of the editor are one: a click on a gap puts the cursor there, and the cursor the user moves puts the point
        connect(scene, &ScenePanel::insertionChosen, editor, &Editor::placeCursor);
        connect(editor, &Editor::userCursorMoved, scene, &ScenePanel::setEditorCursor);
        connect(scene, &ScenePanel::placeholderRequested, editor, &Editor::goToPlaceholder);
        connect(scene, &ScenePanel::spanRequested, editor, &Editor::goToSpan);
        connect(scene, &ScenePanel::exportRequested, this, &Window::exportModel);
        connect(scene, &ScenePanel::editScript, editor, &Editor::applyEdits);
        connect(scene, &ScenePanel::editScriptLive, editor, &Editor::applyEditsLive);
        connect(scene, &ScenePanel::editScriptSilent, editor, &Editor::applyEditsSilent);
        scene->setFastVisibility([this](int line0, bool show) { return show ? view->unparkShape(line0) : view->parkShape(line0); });
        connect(scene, &ScenePanel::rerunRequested, editor, &Editor::onTextChangedDebounce);
        connect(scene, &ScenePanel::highlightLines, view, &View::highlightLines);
        connect(scene, &ScenePanel::sourceLinesMoved, view, &View::moveSourceLines);
        connect(scene, &ScenePanel::focusRequested, view, &View::focusOn);
        // (the gizmo of a model that is selected is drawn at once, before the script has run with its numbers)
        connect(scene, &ScenePanel::provisionalGizmo, view, &View::setProvisionalGizmo);
        connect(scene, &ScenePanel::gizmoModesChanged, view, &View::refreshGizmoModes);
        connect(view, &View::provisionalPressed, scene, &ScenePanel::prepareNow);
        // Selecting in the viewport leaves the keyboard where it is: in the viewport, so that the keys that work on
        // the selection (E, R, G, H, I) go on working, and never in the editor
        connect(view, &View::shapeClicked, this, [=](int line) {
            // (a click on a model selects it alone; a click on empty space, without Shift or Ctrl, deselects all)
            if (line >= 0) scene->selectByClick(line, view->lastClickModelPos());
            else scene->clearSelection();
            view->setFocus(Qt::MouseFocusReason);
        });
        connect(view, &View::dotClicked, this, [=](int line) {
            if (line >= 0) scene->selectByLine(line);
            view->setFocus(Qt::MouseFocusReason);
        });
        connect(view, &View::shapeToggled, this, [=](int line) {
            scene->toggleByLine(line);
            view->setFocus(Qt::MouseFocusReason);
        });
        connect(view, &View::shapesRectSelected, this, [=](QList<int> lines, bool add) {
            scene->selectLines(lines, add);
            view->setFocus(Qt::MouseFocusReason);
        });
        connect(view, &View::outlineInsertRequested, scene, [=](int line, QVector3D press, QVector3D at) { scene->editPoints("insert", line, press, at); });
        // (a press on the surface of a body made of points, moved: the point is put where it was pressed)
        connect(view, &View::surfaceInsertRequested, scene, [=](int line, QVector3D press) { scene->editPoints("insert", line, press, press); });
        // (the corners of an imported mesh: written into its import_model call)
        connect(view, &View::meshCornerEdit, scene, [=](QString op, int line, QList<int> corners) { scene->editPoints(op, line, QVector3D(), QVector3D(), corners.value(0, -1), corners); });
        connect(view, &View::meshCornersSet, scene, [=](int line, QList<int> corners, QList<QVector3D> places) {
            scene->editPoints("mesh_corners_set", line, QVector3D(), QVector3D(), corners.value(0, -1), corners, places);
        });
        connect(view, &View::pointToggleRequested, scene, [=](int line) { scene->editPoints("toggle", line, QVector3D(), QVector3D()); });
        connect(view, &View::radiusVarRequested, scene, [=](int line, int control) { scene->editPoints("radius", line, QVector3D(), QVector3D(), control); });
        connect(scene, &ScenePanel::pointEditDone, view, &View::expectNewPoint);
        connect(view, &View::fieldsRectSelected, this, [=](QStringList keys, bool add) {
            scene->selectFieldKeys(keys, add);
            view->setFocus(Qt::MouseFocusReason);
        });
        connect(view, &View::surfaceSelectRequested, scene, &ScenePanel::addSurfaceSelection);
        connect(view, &View::featureRequested, scene, &ScenePanel::addFeature);
        // The context menus create primitives and operations: the interpreter lists them and writes the calls
        scene->setSupport([this](const QString& function, const QString& arg, QString* error) {
            return editor->callSupport(function, arg, error);
        });
        view->setMenuCatalogSource([this]{ return editor->callSupport("menu_catalog", modellingSuite(), nullptr); });
        view->setLiveSettings([this]{ return editor->callSupport("live_settings", QString(), nullptr); });
        view->setExactResolver([this](const QString& key) -> libfive::Tree {
            const QString text = editor->callSupport("exact_view_tree", key, nullptr);
            const auto address = text.toULongLong();
            if (!address) return libfive::Tree::invalid();
            return libfive::Tree(reinterpret_cast<const libfive::Tree::Data*>(address));
        });
        connect(view, &View::createRequested, scene, &ScenePanel::createFromMenu);
        connect(view, &View::previewRequested, scene, &ScenePanel::previewFromMenu);
        connect(scene, &ScenePanel::previewReady, view, &View::setPreviewMesh);
        connect(view, &View::importRequested, this, [this] { onImportModel(); });
        // A right-click in the text editor, or in the model tree, opens the viewport's menu for the model of that line / row
        connect(editor, &Editor::objectMenuRequested, view, &View::showMenuForLine);
        connect(scene, &ScenePanel::menuRequested, view, &View::showMenuForLine);
        // (the list is asked for once, after a script has run, so that a right-click never waits for Python)
        connect(editor, &Editor::runFinished, view, [=]{
        // (the number of script runs that have ended: the automation verb waitrender reads it, so that it knows a script has run before it decides that nothing is coming)
        view->setProperty("scriptRunsFinished", view->property("scriptRunsFinished").toInt() + 1);
        QElapsedTimer clock;
        clock.start();
        view->loadMenuCatalog();
        if (qEnvironmentVariableIsSet("FIELDES_TIMING")) std::cerr << "[menu] the catalog of the menus was loaded in " << clock.elapsed() << " ms" << std::endl;
    });
        // (what the render cache did, on the cache buttons of the shapes that have it on)
        connect(view, &View::cacheStatesChanged, scene, [=]{ scene->setCacheStates(view->cacheStates()); });
    }

    {   // Status bar: render state on the left, region / resolution on the right
        // (fieldesBuildStamp, declared at the top of the namespace, is in shape.cpp: the time of the executable)
        const QString buildStamp = fieldesBuildStamp();          // (asked now, when the window is made: a window that goes on while the next build replaces the file keeps its own build)
        auto region = new QLabel;
        region->setStyleSheet("color: palette(mid); padding-right: 6px;");
        statusBar()->addPermanentWidget(region);
        {   // The sweep of the render cache folder: a mesh whose script is not among the recently opened files any more, or that has not been used for two weeks, is deleted (shape.cpp); a little after the start and every six hours
            auto sweepCache = [this]() {
                // (fieldesSweepRenderCache, declared at the top of the namespace, is in shape.cpp)
                const QStringList recent = settings.value("recent-files").toStringList();
                std::thread([recent] { fieldesSweepRenderCache(recent); }).detach();
            };
            QTimer::singleShot(20000, this, sweepCache);
            auto sweepTimer = new QTimer(this);
            sweepTimer->setInterval(6 * 60 * 60 * 1000);
            connect(sweepTimer, &QTimer::timeout, this, sweepCache);
            sweepTimer->start();
        }
        {   // Where the keyboard is: a frame round the pane that has it, and a word in the status bar -- the viewport's single keys (W, E, D, R ...) are letters in the script editor
            auto keys = new QLabel;
            keys->setObjectName("KeysLabel");
            keys->setStyleSheet("color: palette(mid); padding-right: 14px;");
            statusBar()->insertPermanentWidget(0, keys);
            auto cue = new FocusCue(this);
            cue->addPane(editor, "editor");
            cue->addPane(view, "viewport");
            // (the keys of the viewport are what its actions say now -- the ones that act only while it has the keyboard -- so a key that is changed or added is here too)
            auto viewKeys = [=]() {
                QStringList out;
                for (QAction* a : view->actions())
                {
                    if (a->shortcutContext() != Qt::WidgetWithChildrenShortcut || a->shortcuts().isEmpty()) continue;
                    // (the first key an action has: the keypad's twin of a key is the same key, and the list is short to read)
                    const QString text = a->shortcuts().first().toString(QKeySequence::NativeText);
                    if (!out.contains(text)) out << text;
                }
                return out.join(", ");
            };
            auto say = [=](const QString& where) {
                if (where == "viewport")
                {
                    keys->setText(T("Keys: viewport"));
                    keys->setToolTip(T("The keyboard is in the viewport (it has the frame): its keys work here (%1). Click the script editor to type in it.").arg(viewKeys()));
                }
                else if (where == "editor")
                {
                    keys->setText(T("Keys: editor"));
                    keys->setToolTip(T("The keyboard is in the script editor (it has the frame): keys type here. The viewport's keys (%1) act once you click the viewport.").arg(viewKeys()));
                }
                else
                {
                    keys->clear();
                    keys->setToolTip(QString());
                }
            };
            connect(cue, &FocusCue::focusedChanged, keys, say);
            say(cue->focused());
        }
        auto shown = std::make_shared<Settings>();
        const auto regionText = [=](const Settings& s) {
            auto fmt = [](float v) { return regionNumber(double(v)); };       // (whole numbers: see regionNumber)
            auto fmtN = [](float v) { return QString::number(v, 'g', 4); };
            const QString dot = QString("   ") + QChar(0x00b7) + "   ";
            region->setText(T("Region (%1, %2, %3) → (%4, %5, %6)   ·   resolution %7   ·   quality %8")
                .arg(fmt(s.min.x())).arg(fmt(s.min.y())).arg(fmt(s.min.z()))
                .arg(fmt(s.max.x())).arg(fmt(s.max.y())).arg(fmt(s.max.z()))
                .arg(fmtN(s.res)).arg(fmtN(s.quality)) + dot + "build " + buildStamp);          // (the build of this window: a picture of it says which build it is from)
        };
        connect(editor, &Editor::settingsChanged, region, [=](Settings s, bool) { *shown = s; regionText(s); });
        connect(view->scenePanel(), &ScenePanel::regionFitted, region, [=](QVector3D lo, QVector3D hi) { shown->min = lo; shown->max = hi; regionText(*shown); });
        auto timer = new QElapsedTimer;
        auto running = new bool(false);
        connect(view, &View::renderBusy, this, [=](bool busy) {
            if (busy && !*running)
            {
                timer->start();   // (the progress bar shows the rendering)
            }
            else if (!busy && *running)
            {
                statusBar()->showMessage(T("Rendered in %1 s")
                    .arg(timer->elapsed() / 1000.0, 0, 'f', 2), 8000);
                // (FIELDES_TIMING: also to stderr, for timing scripts)
                if (qEnvironmentVariableIsSet("FIELDES_TIMING"))
                    std::cerr << "[fieldes] rendered in " << timer->elapsed() / 1000.0 << " s\n";
            }
            *running = busy;
        });
        connect(this, &QObject::destroyed, [=]{ delete timer; delete running; });
    }

    // The window always starts maximized (an engineering tool: the model wants the room); the size it
    // had when last un-maximized, and the editor / viewport split, come back from the last session
    if (!automated)
    {
        if (settings.contains("window-geometry"))
        {
            restoreGeometry(settings.value("window-geometry").toByteArray());
            restoreState(settings.value("window-state").toByteArray());
            layout->restoreState(settings.value("splitter-state").toByteArray());
        }
    }
    if (automated)
    {
        struct NeverActivates : public QObject
        {
            using QObject::QObject;
            bool eventFilter(QObject* o, QEvent* e) override
            {
                if (e->type() == QEvent::Polish && o->isWidgetType() && static_cast<QWidget*>(o)->isWindow())
                    static_cast<QWidget*>(o)->setAttribute(Qt::WA_ShowWithoutActivating);
                return false;
            }
        };
        qApp->installEventFilter(new NeverActivates(qApp));
        setAttribute(Qt::WA_ShowWithoutActivating);
        setWindowFlag(Qt::WindowStaysOnBottomHint);
        setGeometry(screen()->availableGeometry());
    }
    else
    {
        setWindowState(windowState() | Qt::WindowMaximized);
    }

    setWindowTitle("FielDes[*]");
    show();
    if (automated)
    {
        setGeometry(screen()->availableGeometry().adjusted(0, geometry().top() - frameGeometry().top(), 0, 0));          // (the size a maximized window has)
        // (Qt's own notion of the active window, which takes nothing from the system: focus and shortcuts work in a test as they do in use)
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        QApplication::setActiveWindow(this);
        QT_WARNING_POP
    }

    // The guided tour: offered the first time FielDes runs (and from Help after that)
    tour = new Tutorial(this, view, editor, [this]{ return loadTourModel(); }, this);
    connect(tour, &Tutorial::finished, this, [this]{ if (!automated) settings.setValue("tour/done", true); });
    const bool offerTour = !automated && args.filename.isEmpty() && !settings.value("tour/done", false).toBool();

    onNew();
    if (!args.filename.isEmpty() && !openImported(args.filename) && loadFile(args.filename))
    {
        setFilename(args.filename);
    }
    const QString handoff = qEnvironmentVariable("FIELDES_FRESH");
    if (!handoff.isEmpty())
    {
        qunsetenv("FIELDES_FRESH");
        takeOver(handoff);
    }
    if (offerTour && handoff.isEmpty()) QTimer::singleShot(900, tour, &Tutorial::offer);
    // The units numbers are shown in (Settings > Units): what was chosen the last time, given to Python and to what draws.  A scripted test runs on the defaults
    QTimer::singleShot(0, this, [this] { applyUnits(automated ? QJsonObject() : Units::saved()); });
    QTimer::singleShot(0, this, [] { PopOut::restoreFloating(); });

    // Scripted GUI checks (developer facility; see automation.hpp)
    const QString automation_file = qEnvironmentVariable("FIELDES_AUTOMATION");
    if (!automation_file.isEmpty())
    {
        auto a = new Automation(this, this);
        auto script = editor->scriptWidget();
        // exportappto <file>: File > Export as app with the file chosen; previewapp: File > Preview as app
        a->add("exportappto", [=](const QString& path){ exportAppTo(path.trimmed()); });
        // assoc <register|status>: the .fieldesapp file type (this changes the registry of the user: a test undoes it)
        a->add("assoc", [=](const QString& what){
            if (what.trimmed() == "register")
            {
                QString why;
                const bool ok = FileAssociation::registerForUser(&why);
                std::cerr << "automation: assoc register -> " << ok << " " << why.toStdString() << "\n";
            }
            std::cerr << "automation: assoc registered=" << FileAssociation::isRegistered() << "\n";
        });
        a->add("previewapp", [=](const QString&){ onPreviewApp(); });
        // tour <offer|start|goto N|next|back|showme|skip|state>: the guided tour, step by step; prints where it is
        a->add("tour", [=](const QString& args){
            const QString cmd = args.section(' ', 0, 0);
            const QString rest = args.section(' ', 1);
            if (cmd == "offer") tour->offer();
            else if (cmd == "start") tour->start();
            else if (cmd == "goto") tour->goTo(rest.toInt());
            else if (cmd == "next") tour->next();
            else if (cmd == "back") tour->back();
            else if (cmd == "showme") tour->showMe();
            else if (cmd == "skip") tour->skip();
            std::cerr << "automation: tour step " << tour->stepIndex() << "/" << tour->stepCount() - 1 << " ["
                      << tour->stepTitle().toStdString() << "] done=" << tour->stepDone() << " active=" << tour->active()
                      << " demo=" << tour->demoRunning() << "\n";
        });
        a->add("focus", [=](const QString& w){
            if (w == "view") view->setFocus(); else script->setFocus();
        });
        // reportbug: Help > Report a bug (the dialog opens once this command is over, so that the commands after it run while it is open; a scripted run opens no browser)
        a->add("reportbug", [=](const QString&){ QTimer::singleShot(200, this, [this]{ onReportBug(); }); });
        // about: Help > About (the dialog opens once this command is over, so that the commands after it -- a picture of it with grabpopups -- run while it is open)
        a->add("about", [=](const QString&){ QTimer::singleShot(200, this, [this]{ onAbout(); }); });
        a->add("validation", [=](const QString&){ QTimer::singleShot(200, this, [this]{ openValidation(); }); });
        a->add("validationlink", [=](const QString& href){
            if (auto page = findChild<QTextBrowser*>("ValidationText")) emit page->anchorClicked(QUrl(href.trimmed()));
            else std::cerr << "automation: the Validation page is not open" << std::endl;
        });
        // dialog <text|grab <file>|accept|cancel>: the question that is open (a message box of the program, asked while the drop of a drag or any other action waits for the answer: run with
        // FIELDES_SHOW_DIALOGS=1 so that it is asked), read, photographed, or answered as a hand does -- `accept` presses its default button (a question that has none: its Yes, else its Ok), `cancel` its Cancel
        a->add("dialog", [=](const QString& args){
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            const QString verb = args.section(' ', 0, 0).trimmed(), rest = args.section(' ', 1).trimmed();
            if (!box) { std::cerr << "automation: no question is open" << std::endl; return; }
            if (verb == "text")
            {
                std::cerr << "automation: question '" << box->windowTitle().toStdString() << "': " << box->text().toStdString() << "\nautomation: " << box->informativeText().toStdString() << std::endl;
                return;
            }
            if (verb == "grab") { box->grab().save(rest); return; }
            if (verb == "accept")
            {
                // (a Yes / No question has no default button set: QDialog::accept() on it answers nothing -- the program reads that as "no" -- so the button that says yes is pressed)
                if (auto b = box->defaultButton()) b->click();
                else if (auto yes = box->button(QMessageBox::Yes)) yes->click();
                else if (auto ok = box->button(QMessageBox::Ok)) ok->click();
                else box->accept();
                return;
            }
            if (verb == "cancel") { if (auto b = box->button(QMessageBox::Cancel)) b->click(); else box->reject(); return; }
            std::cerr << "automation: dialog <text|grab|accept|cancel>" << std::endl;
        });
        // primitives <open|kind <solid|profile|curve|point|surface|field>|add <name>|remove <name>|rows|close>: the Primitives > Manage primitives window, opened and driven as a hand does (a picture of it with
        // grabpopups); `rows` writes what the list has, one `name|on|built-in` per line, to the log
        a->add("primitives", [=](const QString& args){
            const QString verb = args.section(' ', 0, 0).trimmed(), rest = args.section(' ', 1).trimmed();
            PrimitivesDialog* d = openPrimitivesDialog();
            if (verb == "open") return;
            if (verb == "close") { d->close(); return; }
            if (verb == "kind")
            {
                if (auto box = d->findChild<QComboBox*>()) box->setCurrentIndex(std::max(0, box->findData(rest)));
                return;
            }
            if (verb == "add") { std::cerr << "automation: primitives add " << rest.toStdString() << ": " << (d->addSelection(rest) ? "done" : "refused") << std::endl; return; }
            if (verb == "remove") { std::cerr << "automation: primitives remove " << rest.toStdString() << ": " << (d->removeEntry(rest) ? "done" : "refused") << std::endl; return; }
            // rename <name> <new name>: the library's answer, without the editor of the row; edit <name> <new name>: the Rename button, the new name typed over the old one, Return
            if (verb == "rename" || verb == "edit")
            {
                const QString name = rest.section(' ', 0, 0), label = rest.section(' ', 1).trimmed();
                const bool ok = verb == "rename" ? d->renameEntry(name, label) : d->editEntry(name, label);
                std::cerr << "automation: primitives " << verb.toStdString() << " " << name.toStdString() << " -> " << label.toStdString() << ": " << (ok ? "done" : "refused") << std::endl;
                return;
            }
            // dropdown [file]: the list of kinds opened; with a file the list is photographed as well (the popup window itself and its rows, <file>.rows.png), for the popup is not always in a grab of the window
            if (verb == "dropdown")
            {
                if (auto box = d->findChild<QComboBox*>())
                {
                    box->showPopup();
                    QApplication::processEvents();
                    if (!rest.isEmpty() && box->view())
                    {
                        box->view()->window()->grab().save(rest);
                        box->view()->viewport()->grab().save(rest + ".rows.png");
                    }
                }
                return;
            }
            if (verb == "rows")
            {
                std::cerr << "automation: primitives kind " << d->kind().toStdString() << ":" << std::endl;
                for (const QString& row : d->rows()) std::cerr << "automation:   " << row.toStdString() << std::endl;
                return;
            }
            std::cerr << "automation: primitives <open|kind|add|remove|rename|edit|dropdown|rows|close>" << std::endl;
        });
        // theme <light|dark|reset|color <role> <#rrggbb>|open|close|grab <file>>: the colours of Settings > Theme, without writing the choice into the settings (a test must not change the
        // user's); `open` shows the dialog of the menu, `grab` photographs it
        a->add("theme", [=](const QString& args){
            const QString verb = args.section(' ', 0, 0).trimmed().toLower(), rest = args.section(' ', 1).trimmed();
            if (verb == "light" || verb == "dark") { Theme::setMode(verb == "dark" ? Theme::Mode::Dark : Theme::Mode::Light, false); applyTheme(); return; }
            if (verb == "reset") { Theme::resetColors(false); applyTheme(); return; }
            if (verb == "color")
            {
                const QColor c(rest.section(' ', 1).trimmed());
                if (!c.isValid()) { std::cerr << "automation: theme color <role> <#rrggbb>" << std::endl; return; }
                Theme::setColor(rest.section(' ', 0, 0).trimmed(), c, false);
                applyTheme();
                return;
            }
            if (verb == "open") { openThemeDialog(); return; }
            if (verb == "close") { if (m_themeDialog) m_themeDialog->close(); return; }
            if (verb == "grab") { if (m_themeDialog) m_themeDialog->grab().save(rest); else std::cerr << "automation: the theme dialog is not open" << std::endl; return; }
            std::cerr << "automation: theme <light|dark|reset|color|open|close|grab>" << std::endl;
        });
        // console <open|close|run <python, "\n" for a new line>|dump <file>|grab <file>>: the terminal under the editor: the cursor in its line (open) or back in the script (close), driven as a hand does (`run` waits for the answer),
        // its text written to a file, or photographed with the editor
        a->add("console", [=](const QString& args){
            const QString verb = args.section(' ', 0, 0).trimmed().toLower();
            QString rest = args.section(' ', 1);
            if (verb == "open") { editor->focusConsole(); return; }
            if (verb == "close") { editor->scriptWidget()->setFocus(); return; }
            if (verb == "start")
            {
                rest.replace("\\n", "\n");
                editor->runConsole(rest);
                return;
            }
            if (verb == "run")
            {
                rest.replace("\\n", "\n");
                editor->runConsole(rest);
                QElapsedTimer waited;
                waited.start();
                while (editor->consoleBusy() && waited.elapsed() < 30000) QApplication::processEvents(QEventLoop::AllEvents, 50);
                return;
            }
            if (verb == "dump")
            {
                QFile f(rest.trimmed());
                if (f.open(QIODevice::WriteOnly | QIODevice::Text)) f.write(editor->consoleText().toUtf8());
                return;
            }
            if (verb == "grab") { editor->grab().save(rest.trimmed()); return; }
            std::cerr << "automation: console <open|close|run|dump|grab>" << std::endl;
        });
        // navigation <default|blender|touchpad>: the mouse gestures of the view (Settings > Navigation), without writing the choice into the settings
        a->add("navigation", [=](const QString& what){
            const QString w = what.trimmed();
            view->setNavigationPreset(w == "blender" ? View::NAV_BLENDER : w == "touchpad" ? View::NAV_TOUCHPAD : w == "leftturn" ? View::NAV_LEFT_TURN : View::NAV_DEFAULT);
        });
        // units [<length> [<force> [<stress> [<mass> [<temperature>]]]]]: the units numbers are shown in (Settings > Units), set as the dialog sets them but without writing the choice into the
        // settings: `units in N psi kg F`; `units default` (or none) is the units the program works in
        a->add("units", [=](const QString& args){
            QJsonObject choice;
            const QStringList given = args.split(' ', Qt::SkipEmptyParts);
            const QStringList quantities = Units::quantities();
            if (!(given.size() == 1 && given[0] == "default"))
                for (int i = 0; i < given.size() && i < quantities.size(); ++i) choice[quantities[i]] = given[i];
            applyUnits(choice, false);
        });
        // solver <name>: the dialog of Settings > Solver opened (when it is not), with the solver of that name chosen in its list
        a->add("solver", [=](const QString& name){
            if (!m_solverDialog) openSolverDialog();
            auto list = m_solverDialog ? m_solverDialog->findChild<QListWidget*>("SolverList") : nullptr;
            for (int i = 0; list && i < list->count(); ++i)
                if (list->item(i)->text().startsWith(name.trimmed() + " ")) { list->setCurrentRow(i); return; }
            std::cerr << "automation: no solver called " << name.trimmed().toStdString() << std::endl;
        });
        // press <objectName>: a button of a window of the program (SolverReset, SolverPrevious, SolverSave ... of the solver dialog) clicked, as a hand does.  The click is made a moment LATER, from the
        // event loop: a button that asks a question (Reset to default) runs a loop of its own until it is answered, and clicked inside this verb -- or inside the processEvents that follows every
        // verb -- it would hold the automation file at that line for good, so that the `dialog accept` under it was never read.  Put a `wait` under `press`
        a->add("press", [=](const QString& name){
            for (QWidget* w : QApplication::topLevelWidgets())
                if (auto b = w->findChild<QAbstractButton*>(name.trimmed()))
                {
                    QPointer<QAbstractButton> button(b);
                    QTimer::singleShot(300, b, [button]{ if (button) button->click(); });
                    return;
                }
            std::cerr << "automation: no button called " << name.trimmed().toStdString() << std::endl;
        });
        // projection <perspective|orthographic>: the camera's projection (View > Projection), without writing the choice into the settings: a picture of a thin layer is read with no perspective
        a->add("projection", [=](const QString& what){
            if (what.trimmed().startsWith("ortho")) view->toOrthographic(); else view->toPerspective();
        });
        // stdview <front|rear|right|left|top|bottom|iso>: one of the standard views (View menu; the keys 1, 3, 7, 0 as shortcuts), set directly: a key sent to a window that is not the active
        // one does not make a shortcut, and a picture of a test has to show the view it says
        a->add("stdview", [=](const QString& what){
            const QString w = what.trimmed().toLower();
            int which = View::VIEW_ISO;
            if (w == "front") which = View::VIEW_FRONT;
            else if (w == "rear" || w == "back") which = View::VIEW_BACK;
            else if (w == "right") which = View::VIEW_RIGHT;
            else if (w == "left") which = View::VIEW_LEFT;
            else if (w == "top") which = View::VIEW_TOP;
            else if (w == "bottom") which = View::VIEW_BOTTOM;
            view->standardView(which);
        });
        a->add("suite", [=](const QString& what){
            qputenv("FIELDES_MODELLING_SUITE", what.trimmed().toLower().toUtf8());
            view->reloadMenuCatalog();
            QStringList names;
            for (const auto v : QJsonDocument::fromJson(editor->callSupport("menu_catalog", modellingSuite(), nullptr).toUtf8()).object()["primitives"].toArray())
                names << v.toObject()["name"].toString();
            std::cerr << "automation: suite " << modellingSuite().toStdString() << " primitives " << names.join(",").toStdString() << std::endl;
        });
        // panels on|off: the model tree over the viewport shown or hidden, for pictures of the part that nothing covers.  The setting of the user's window (View > Model tree) is not touched: it is the panel only
        a->add("panels", [=](const QString& what){ view->scenePanel()->setVisible(what.trimmed().toLower() != "off"); });
        // popout <key>: an element of the window is pulled out into a window of its own, or put back (popout.hpp); popouts: which are, and which there are
        a->add("popout", [=](const QString& what){ if (auto p = PopOut::find(what.trimmed())) p->toggle(); else std::cerr << "automation: popout: no element called " << what.trimmed().toStdString() << "\n"; });
        a->add("popouts", [=](const QString&){ std::cerr << "automation: popouts there " << PopOut::keys().join(",").toStdString() << " out " << PopOut::floatingKeys().join(",").toStdString() << "\n"; });
        // popgrab <key> <path>: a picture of the window a pane was pulled out into (the `grab` of the main window does not show it)
        a->add("popgrab", [=](const QString& args){
            const QString key = args.trimmed().section(' ', 0, 0);
            const QString path = args.trimmed().mid(key.size()).trimmed();
            PopOut* p = PopOut::find(key);
            if (!p || !p->floating() || !p->window()) { std::cerr << "automation: popgrab: " << key.toStdString() << " is not out\n"; return; }
            p->window()->grab().save(path);
        });
        a->add("popmove", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            PopOut* po = p.size() >= 3 ? PopOut::find(p[0]) : nullptr;
            if (!po || !po->floating() || !po->window()) { std::cerr << "automation: popmove <key> <x> <y>: that pane is not out\n"; return; }
            po->window()->move(p[1].toInt(), p[2].toInt());
            QApplication::processEvents();
        });
        a->add("popwhere", [=](const QString& args){
            PopOut* po = PopOut::find(args.trimmed());
            if (!po || !po->floating() || !po->window()) { std::cerr << "automation: popwhere: " << args.trimmed().toStdString() << " is not out\n"; return; }
            const QRect f = po->window()->frameGeometry();
            bool seen = false;
            for (QScreen* s : QGuiApplication::screens())
            {
                const QRect part = s->availableGeometry().intersected(f);
                if (part.width() >= 120 && part.height() >= 40) seen = true;
            }
            std::cerr << "automation: popwhere " << args.trimmed().toStdString() << " " << f.x() << " " << f.y() << " " << f.width() << " " << f.height() << " on a screen " << (seen ? "yes" : "NO") << "\n";
        });
        // focusstate: the pane that has the keyboard (the one the frame is round), and the word and the tooltip the status bar gives it
        a->add("focusstate", [=](const QString&){
            const auto cue = findChild<FocusCue*>();
            const auto keys = statusBar()->findChild<QLabel*>("KeysLabel");
            std::cerr << "automation: focus pane=[" << (cue ? cue->focused().toStdString() : "no cue") << "] label=[" << (keys ? keys->text().toStdString() : "")
                      << "] tip=[" << (keys ? keys->toolTip().toStdString() : "") << "]" << std::endl;
        });
        // waitrender [seconds [seconds to start]]: go on when the WINDOW says that it is finished: the script has run to
        // its end, none is running, and nothing is left to render or to write (at most that long; 1800 s by default).
        // The seconds to start (default 20) count only while no script has run and none is running
        a->add("waitrender", [=](const QString& args){
            const auto parts = args.split(' ', Qt::SkipEmptyParts);
            const qint64 limit = (parts.isEmpty() ? 1800 : parts[0].toInt()) * 1000;
            const qint64 startWindow = (parts.size() > 1 ? parts[1].toInt() : 20) * 1000;
            QElapsedTimer total;
            total.start();
            QEventLoop loop;
            QTimer poll;
            // (a render that is kicked off and over between two looks is seen by the view's own signal: it starts the quiet time again)
            int kicked = 0;
            const QMetaObject::Connection kickedConnection = QObject::connect(view, &View::startRender, [&kicked]() { ++kicked; });
            qint64 idleSince = -1;
            bool finished = false;
            QObject::connect(&poll, &QTimer::timeout, [&]() {
                const bool ranOnce = view->property("scriptRunsFinished").toInt() > 0;
                if (editor->scriptRunning() || view->workPending() || kicked > 0) idleSince = -1;
                else if (idleSince < 0) idleSince = total.elapsed();
                kicked = 0;
                finished = ranOnce && idleSince >= 0 && total.elapsed() - idleSince >= 600;
                const bool noScript = !ranOnce && idleSince >= 0 && total.elapsed() > startWindow;
                if (finished || noScript || total.elapsed() > limit)
                    loop.quit();
            });
            poll.start(200);
            loop.exec();
            QObject::disconnect(kickedConnection);
            std::cerr << "automation: " << (finished ? "finished" : "NOT finished") << " after " << total.elapsed() / 1000 << " s" << std::endl;
        });
        // waitdemo [seconds]: wait until the "Show me" of the guided tour has finished and put everything back (at most that long; 300 s by default) -- the step is walked through as a hand does,
        // the solve and the render it made are waited for, and then the next step may be asked for
        a->add("waitdemo", [=](const QString& args){
            const qint64 limit = (args.trimmed().isEmpty() ? 300 : args.trimmed().toInt()) * 1000;
            QElapsedTimer total;
            total.start();
            QEventLoop loop;
            QTimer poll;
            QObject::connect(&poll, &QTimer::timeout, [&]() {
                if (!(tour && tour->demoRunning()) || total.elapsed() > limit) loop.quit();
            });
            poll.start(200);
            loop.exec();
            std::cerr << "automation: the show was over after " << total.elapsed() / 1000 << " s" << std::endl;
        });
        // waitdemohold [seconds]: wait until what a "Show me" of the tour made is finished and on the screen (before it is put back), or until the show is over -- the moment for a grab or a dump
        a->add("waitdemohold", [=](const QString& args){
            const qint64 limit = (args.trimmed().isEmpty() ? 300 : args.trimmed().toInt()) * 1000;
            QElapsedTimer total;
            total.start();
            QEventLoop loop;
            QTimer poll;
            QObject::connect(&poll, &QTimer::timeout, [&]() {
                if (!(tour && tour->demoRunning()) || tour->demoHolding() || total.elapsed() > limit) loop.quit();
            });
            poll.start(100);
            loop.exec();
            std::cerr << "automation: the show is on the screen after " << total.elapsed() / 1000 << " s (holding=" << (tour && tour->demoHolding()) << ")" << std::endl;
        });
        a->add("quit", [=](const QString&){
            editor->setModified(false);
            QTimer::singleShot(0, this, [this] { close(); });
        });
        // closeasks: the window is closed as the user's hand closes it, and the question about unsaved work is asked if there is one (a question is read with `dialog text`, answered with `dialog cancel` or `accept`) --
        // for the test that leaving the guided tour leaves nothing to save
        a->add("closeasks", [=](const QString&){
            QTimer::singleShot(200, this, [this] { close(); });
        });
        a->add("cursor", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 2) return;
            QTextCursor c(script->document()->findBlockByNumber(p[0].toInt()));
            c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, p[1].toInt());
            script->setTextCursor(c);
            script->setFocus();
        });
        // hoverdoc <line> <column>: hover the (0-based) place of the script as a hand does, and say what the tooltip shows
        a->add("hoverdoc", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 2) return;
            QTextCursor c(script->document()->findBlockByNumber(p[0].toInt()));
            c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, p[1].toInt());
            const QPoint at = script->viewport()->mapTo(script, script->cursorRect(c).center());     // (the hand's place: in the widget, beside the gutter)
            QToolTip::hideText();
            QHelpEvent help(QEvent::ToolTip, at, script->mapToGlobal(at));
            QApplication::sendEvent(script, &help);
            QApplication::processEvents();
            std::cerr << "automation: tooltip '" << QToolTip::text().toStdString() << "'\n";
        });
        // seltext <text>: select the first place of the script that has this text, as a hand does with the mouse (what is typed next
        // replaces it); seltext+ <text>: the next place after the cursor
        a->add("seltext", [=](const QString& text){
            QTextCursor c = script->document()->find(text);
            if (c.isNull()) { std::cerr << "automation: no text '" << text.toStdString() << "'\n"; return; }
            script->setTextCursor(c);
            script->setFocus();
        });
        // bpdump: the (1-based) lines of the breakpoints, in the log
        a->add("bpdump", [=](const QString&){
            std::cerr << "automation: breakpoints";
            for (const int l : script->breakpoints()) std::cerr << " " << l;
            std::cerr << std::endl;
        });
        // gutterclick <line>: click the editor gutter's breakpoint column at a (0-based) line
        a->add("gutterclick", [=](const QString& args){
            QTextCursor c(script->document()->findBlockByNumber(args.toInt()));
            const QPoint pos(4, script->cursorRect(c).center().y());
            QMouseEvent e(QEvent::MouseButtonPress, pos, script->mapToGlobal(pos),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            script->gutterPressed(&e);
        });
        // tabdump <file>: the text of the tab being edited; tabcursor <line> <column>: its cursor;
        // tabselect <index>: show a tab
        // fold <line>: the fold of the (0-based) line, as a click on its arrow in the gutter does (closed when open, open when closed)
        a->add("fold", [=](const QString& args){
            const int line = args.toInt();
            script->setFolded(line, !script->isFolded(line));
        });
        a->add("tabdump", [=](const QString& path){
            QFile f(path);
            if (f.open(QIODevice::WriteOnly)) f.write(editor->scriptWidget()->toPlainText().toUtf8());
        });
        a->add("tabcursor", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 2) return;
            auto s = editor->scriptWidget();
            QTextCursor c(s->document()->findBlockByNumber(p[0].toInt()));
            c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, p[1].toInt());
            s->setTextCursor(c);
            s->setFocus();
        });
        a->add("tabselect", [=](const QString& index){
            const int i = index.toInt();
            for (int k = 0; k < i; ++k) editor->nextTab();
            if (i == 0) editor->showScriptTab();
        });
        a->add("dump", [=](const QString& path){
            QFile f(path);
            if (f.open(QIODevice::WriteOnly)) f.write(editor->getScript().toUtf8());
        });
        // outdump <file>: the text of the output pane (what the script printed, its error)
        a->add("outdump", [=](const QString& path){
            QFile f(path);
            if (f.open(QIODevice::WriteOnly))
                if (auto o = editor->findChild<QPlainTextEdit*>("Output")) f.write(o->toPlainText().toUtf8());
        });
        a->add("ctrlclick", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 2) return;
            QTextCursor c(script->document()->findBlockByNumber(p[0].toInt()));
            c.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, p[1].toInt());
            const QPoint pos = script->cursorRect(c).center() + QPoint(2, 0);
            QMouseEvent press(QEvent::MouseButtonPress, pos, script->viewport()->mapToGlobal(pos),
                              Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
            QApplication::sendEvent(script->viewport(), &press);
            QMouseEvent release(QEvent::MouseButtonRelease, pos, script->viewport()->mapToGlobal(pos),
                                Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
            QApplication::sendEvent(script->viewport(), &release);
        });
        // tree <column> <text prefix>: click a model-tree row (column 0 =
        // name, 1 = eye, 2 = action); treedbl <text prefix>: double-click
        // (a row by the start of its name; `model@statement`: the row of the model under that statement, a shadow too)
        auto findRow = [=](const QString& prefix) -> QTreeWidgetItem* {
            auto scene = view->scenePanel();
            auto tree = scene->findChild<QTreeWidget*>();
            if (!tree) return nullptr;
            const int at = prefix.indexOf('@');
            if (at > 0) return scene->rowUnder(prefix.mid(at + 1).trimmed(), prefix.left(at).trimmed());
            // (a name ending in `$` is the whole text of the row: `spline_1$` is not `spline_1_m1`)
            const bool exact = prefix.endsWith('$');
            for (auto row : tree->findItems(exact ? prefix.left(prefix.size() - 1) : prefix, (exact ? Qt::MatchExactly : Qt::MatchStartsWith) | Qt::MatchRecursive, 0))
            {
                if (!scene->isShadow(row)) return row;
            }
            return nullptr;
        };
        a->add("tree", [=](const QString& args){
            const int col = args.section(' ', 0, 0).toInt();
            auto row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            tree->setCurrentItem(row);
            emit tree->itemClicked(row, col);
        });
        a->add("import", [=](const QString& path){ importModel(path); });
        a->add("exportmesh", [=](const QString& path){
            export_filename = path.trimmed();
            connect(view, &View::meshesReady, this, &Window::onExportReady);
            view->checkMeshes();
        });
        a->add("click", [=](const QString& name){
            if (auto b = findChild<QAbstractButton*>(name.trimmed())) b->click();
            else std::cerr << "automation: no button " << name.toStdString() << std::endl;
        });
        a->add("propdrag", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 3) return;
            auto b = findChild<QAbstractButton*>(p[0]);
            if (!b)
            {
                std::cerr << "automation: no button " << p[0].toStdString() << std::endl;
                return;
            }
            const QPoint from = b->mapToGlobal(b->rect().center());
            const QPoint to = mapToGlobal(QPoint(p[1].toInt(), p[2].toInt()));
            auto send = [&](QEvent::Type t, const QPoint& global, Qt::MouseButton button, Qt::MouseButtons buttons) {
                QMouseEvent e(t, b->mapFromGlobal(global), global, global, button, buttons, Qt::NoModifier);
                QApplication::sendEvent(b, &e);
            };
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 12; ++i) send(QEvent::MouseMove, from + (to - from) * i / 12, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
            std::cerr << "automation: propdrag " << p[0].toStdString() << " from " << from.x() << "," << from.y() << " to " << to.x() << "," << to.y() << std::endl;
        });
        // param <key> <text>: type into a field of the menu that asks for what an entry of the creation menus writes (a volume fraction, a force...)
        a->add("param", [=](const QString& args){
            const QString key = args.section(' ', 0, 0);
            if (auto f = findChild<QLineEdit*>("param_" + key)) f->setText(args.section(' ', 1));
            else if (auto c = findChild<QComboBox*>("param_" + key)) c->setCurrentText(args.section(' ', 1));
            else std::cerr << "automation: no field param_" << key.toStdString() << std::endl;
        });
        // slider <object name> <value>: set a slider (the result card's step: resultStep)
        a->add("slider", [=](const QString& args){
            const QString name = args.section(' ', 0, 0);
            if (auto s = findChild<QSlider*>(name)) s->setValue(args.section(' ', 1).toInt());
            else std::cerr << "automation: no slider " << name.toStdString() << std::endl;
        });
        a->add("sectionaxis", [=](const QString& axis){
            if (auto b = findChild<QAbstractButton*>("sectionAxis" + axis.trimmed().toUpper())) b->click();
        });
        // sectiondrag <fraction>: drag the plane's handle along its arrow
        a->add("sectiondrag", [=](const QString& v){
            QPointF knob, tip;
            if (!view->sectionHandlePoints(knob, tip))
            {
                std::cerr << "automation: no section handle" << std::endl;
                return;
            }
            const QPoint from = knob.toPoint();
            const QPoint to = (knob + (tip - knob) * v.toDouble()).toPoint();
            auto send = [&](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int k = 1; k <= 10; ++k)
            {
                send(QEvent::MouseMove, from + (to - from) * k / 10, Qt::NoButton, Qt::LeftButton);
            }
            send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
            std::cerr << "automation: dragged handle " << from.x() << "," << from.y()
                      << " -> " << to.x() << "," << to.y() << std::endl;
        });
        // combo <objectName> <index>, slider <objectName> <value>
        a->add("combo", [=](const QString& args){
            if (auto c = findChild<QComboBox*>(args.section(' ', 0, 0))) c->setCurrentIndex(args.section(' ', 1).toInt());
            else std::cerr << "automation: no combo " << args.toStdString() << std::endl;
        });
        a->add("slider", [=](const QString& args){
            if (auto s = findChild<QSlider*>(args.section(' ', 0, 0))) s->setValue(args.section(' ', 1).toInt());
            else std::cerr << "automation: no slider " << args.toStdString() << std::endl;
        });
        a->add("sectionpos", [=](const QString& v){
            if (auto s = findChild<QSlider*>("sectionOffset")) s->setValue(v.toInt());
        });
        // viewmouse <move|click|dbl|rclick|press|drag|release> <x> <y> [mods]: mouse event in the viewport
        // (press, drag and release are one drag in pieces, so that a picture can be taken in the middle of it);
        // viewmouse dragto <x> <y> <x2> <y2> [mods]: a whole drag.  mods: ctrl, shift, ctrl+shift, and middle (the
        // middle button instead of the left one: press, drag, release and dragto).
        // A click gives the viewport the keyboard first, as a real one does (events sent from here do not)
        a->add("viewmouse", [=](const QString& args){
            auto p = args.split(' ', Qt::SkipEmptyParts);
            Qt::KeyboardModifiers mods = Qt::NoModifier;
            Qt::MouseButton btn = Qt::LeftButton;
            if (!p.isEmpty() && !p.last().isEmpty() && !p.last()[0].isDigit() && p.last()[0] != '-' && p.size() > 3)
            {
                const QString m = p.takeLast().toLower();
                if (m.contains("ctrl")) mods |= Qt::ControlModifier;
                if (m.contains("shift")) mods |= Qt::ShiftModifier;
                if (m.contains("alt")) mods |= Qt::AltModifier;
                if (m.contains("middle")) btn = Qt::MiddleButton;
                if (m.contains("right")) btn = Qt::RightButton;
            }
            if (p.size() < 3) return;
            const QPoint pos(p[1].toInt(), p[2].toInt());
            auto send = [&](QEvent::Type t, QPoint at, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, at, view->mapToGlobal(at), b, bs, mods);
                QApplication::sendEvent(view, &e);
            };
            auto takeFocus = [&]{ if (view->focusPolicy() & Qt::ClickFocus) view->setFocus(Qt::MouseFocusReason); };
            if (p[0] == "move")
            {
                send(QEvent::MouseMove, pos, Qt::NoButton, Qt::NoButton);
                return;
            }
            if (p[0] == "rclick")
            {
                // (a right-click that does not move opens a context menu: on a shape, or on empty space)
                send(QEvent::MouseMove, pos, Qt::NoButton, Qt::NoButton);
                takeFocus();
                send(QEvent::MouseButtonPress, pos, Qt::RightButton, Qt::RightButton);
                send(QEvent::MouseButtonRelease, pos, Qt::RightButton, Qt::NoButton);
                return;
            }
            if (p[0] == "press") { takeFocus(); send(QEvent::MouseButtonPress, pos, btn, btn); return; }
            if (p[0] == "drag") { send(QEvent::MouseMove, pos, Qt::NoButton, btn); return; }
            if (p[0] == "release") { send(QEvent::MouseButtonRelease, pos, btn, Qt::NoButton); return; }
            if (p[0] == "dragto" && p.size() >= 5)
            {
                const QPoint to(p[3].toInt(), p[4].toInt());
                takeFocus();
                send(QEvent::MouseButtonPress, pos, btn, btn);
                for (int k = 1; k <= 8; ++k)
                    send(QEvent::MouseMove, pos + (to - pos) * k / 8, Qt::NoButton, btn);
                send(QEvent::MouseButtonRelease, to, btn, Qt::NoButton);
                return;
            }
            takeFocus();
            send(p[0] == "dbl" ? QEvent::MouseButtonDblClick : QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        });
        a->add("snapcheck", [=](const QString& args){
            QString rest = args.trimmed();
            const bool place = rest.startsWith("place");
            if (place) rest = rest.mid(5).trimmed();
            const int shown = rest.isEmpty() ? 12 : rest.toInt();
            std::cerr << view->snapSelfCheck(shown, place).toStdString() << std::flush;
        });
        // winmouse <move|press|drag|release> <x> <y>: a left-button mouse event at a place of the WINDOW (the coordinates of a picture of it), delivered the way a real one is: to the
        // widget that is on top there -- the tour's blocker and layer, the card, whatever stands over the viewport -- and, once a button is down, to the widget that took the press
        auto winGrab = std::make_shared<QPointer<QWidget>>();
        a->add("winmouse", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 3) return;
            const QPoint at(p[1].toInt(), p[2].toInt());
            QWidget* target = (p[0] == "drag" || p[0] == "release") && *winGrab ? winGrab->data() : childAt(at);
            if (!target) target = this;
            const QPoint local = target->mapFrom(this, at);
            if (p[0] == "dclick")
            {
                // (a double click as a hand makes it -- the press, the release, the double click and its release --: what a list does to start the editor of a name)
                for (const QEvent::Type t : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease, QEvent::MouseButtonDblClick, QEvent::MouseButtonRelease})
                {
                    QMouseEvent d(t, local, at, target->mapToGlobal(local), Qt::LeftButton, t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(target, &d);
                }
                std::cerr << "automation: winmouse dclick reached " << target->metaObject()->className() << " " << target->objectName().toStdString() << std::endl;
                return;
            }
            // (mpress, mdrag, mrelease: the same with the middle button, which pans the picture of a card)
            const bool middle = p[0] == "mpress" || p[0] == "mdrag" || p[0] == "mrelease";
            const QString kind = middle ? p[0].mid(1) : p[0];
            const Qt::MouseButton button = middle ? Qt::MiddleButton : Qt::LeftButton;
            if (middle && kind != "press" && *winGrab) target = winGrab->data();
            const QPoint here = target->mapFrom(this, at);
            const QEvent::Type type = kind == "press" ? QEvent::MouseButtonPress : kind == "release" ? QEvent::MouseButtonRelease : QEvent::MouseMove;
            const bool down = kind == "press" || kind == "drag";
            if (kind == "press")
        {
            *winGrab = target;
            // (a real click gives the keyboard to what it presses; an event that is sent does not, so it is done here, and a number box can then be typed into)
            for (QWidget* w = target; w; w = w->parentWidget())
                if (w->focusPolicy() & Qt::ClickFocus) { w->setFocus(Qt::MouseFocusReason); break; }
        }
            QMouseEvent e(type, here, at, target->mapToGlobal(here), kind == "move" || kind == "drag" ? Qt::NoButton : button, down ? button : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(target, &e);
            if (kind == "release") *winGrab = nullptr;
            std::cerr << "automation: winmouse " << p[0].toStdString() << " reached " << target->metaObject()->className() << " " << target->objectName().toStdString() << std::endl;
        });
        // winrclick <x> <y> [menu]: a right click at a place of the WINDOW, as a hand makes it -- the right button pressed and let go, then the context menu, to the widget that is on top there; the menu opens once
        // this command is over, so that the commands after it (`popup dump`, `popup pick`, a picture) run while it is open.  `menu`: only the context menu, without the press and the release (which go on up to
        // the viewport when nothing answers them, and open the viewport's own menu): what the widget under the place says to a request for its menu
        a->add("winrclick", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 2) return;
            const QPoint at(p[0].toInt(), p[1].toInt());
            QPointer<QWidget> target = childAt(at);
            if (!target) target = this;
            const QPoint local = target->mapFrom(this, at);
            const QPoint global = target->mapToGlobal(local);
            const bool menuOnly = p.size() > 2 && p[2] == "menu";
            std::cerr << "automation: winrclick reached " << target->metaObject()->className() << " " << target->objectName().toStdString() << std::endl;
            // (all of it once this command is over: a widget that answers the release of the button with a menu -- the error banner of the viewport -- keeps the loop of its menu in its own call, and the
            // commands after this one would wait for the end of it)
            QTimer::singleShot(100, this, [target, at, local, global, menuOnly] {
                if (!target) return;
                if (!menuOnly)
                {
                    QMouseEvent press(QEvent::MouseButtonPress, local, at, global, Qt::RightButton, Qt::RightButton, Qt::NoModifier);
                    QApplication::sendEvent(target, &press);
                    QMouseEvent release(QEvent::MouseButtonRelease, local, at, global, Qt::RightButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(target, &release);
                    if (!target) return;
                }
                QContextMenuEvent menu(QContextMenuEvent::Mouse, local, global, Qt::NoModifier);
                QApplication::sendEvent(target, &menu);
            });
        });
        // clipboard: what the clipboard holds, written to the log (the text that a "Copy the text" of a card put there)
        a->add("clipboard", [=](const QString&){
            std::cerr << "automation: clipboard: [" << QGuiApplication::clipboard()->text().toStdString() << "]" << std::endl;
        });
        // viewwheel <x> <y> <delta> [shift|ctrl|shift+ctrl]: a turn of the mouse wheel over the viewport (120 is one notch), with Shift and/or Ctrl held when asked
        a->add("viewwheel", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 3) return;
            const QPoint pos(p[0].toInt(), p[1].toInt());
            Qt::KeyboardModifiers mods = Qt::NoModifier;
            if (p.size() > 3 && p[3].toLower().contains("shift")) mods |= Qt::ShiftModifier;
            if (p.size() > 3 && p[3].toLower().contains("ctrl")) mods |= Qt::ControlModifier;
            QWheelEvent e(QPointF(pos), QPointF(view->mapToGlobal(pos)), QPoint(), QPoint(0, p[2].toInt()), Qt::NoButton, mods, Qt::NoScrollPhase, false);
            QApplication::sendEvent(view, &e);
        });
        // treeclick <none|ctrl|shift> <text prefix>: a real click (mouse events, with the modifier held) on the name of a
        // model-tree row, so that Ctrl and Shift select several rows as they do for a user
        a->add("treeclick", [=](const QString& args){
            const QString m = args.section(' ', 0, 0).toLower();
            Qt::KeyboardModifiers mods = Qt::NoModifier;
            if (m.contains("ctrl")) mods |= Qt::ControlModifier;
            if (m.contains("shift")) mods |= Qt::ShiftModifier;
            auto row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            tree->scrollToItem(row);
            QApplication::processEvents();
            // (a scene that arrives there makes the rows again: the row is found again)
            row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            const QPoint pos = QPoint(tree->columnViewportPosition(0) + tree->columnWidth(0) / 2, tree->visualItemRect(row).center().y());
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, tree->viewport()->mapToGlobal(pos), b, bs, mods);
                QApplication::sendEvent(tree->viewport(), &e);
            };
            send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
        });
        // treecontext <text prefix>: a right-click on the name of a model-tree row -- its menu opens as it does for a hand (then popup dump / popup grab / popup pick work on it)
        a->add("treecontext", [=](const QString& args){
            auto row = findRow(args.trimmed());
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            tree->scrollToItem(row);
            QApplication::processEvents();
            row = findRow(args.trimmed());
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            const QPoint pos = QPoint(tree->columnViewportPosition(0) + tree->columnWidth(0) / 2, tree->visualItemRect(row).center().y());
            QContextMenuEvent e(QContextMenuEvent::Mouse, pos, tree->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(tree->viewport(), &e);
        });
        // treebutton <column> <text prefix>: a real click (mouse events) on a button of a model-tree row: 1 the eye, 2 the gizmo, 3 the
        // lock, 4 the cache, 5 reimport, 6 reset, 7 delete -- the way a hand clicks it, which selects the row first
        a->add("treebutton", [=](const QString& args){
            const int col = args.section(' ', 0, 0).toInt();
            auto row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            tree->scrollToItem(row);
            QApplication::processEvents();
            // (a scene that arrives there makes the rows again: the row is found again)
            row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            const QPoint pos(tree->columnViewportPosition(col) + tree->columnWidth(col) / 2, tree->visualItemRect(row).center().y());
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, tree->viewport()->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(tree->viewport(), &e);
            };
            send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
        });
        // treerclick <text prefix>: a right-click on the name of a model-tree row (an empty prefix: the empty space under the rows)
        a->add("treerclick", [=](const QString& args){
            auto tree = view->scenePanel()->findChild<QTreeWidget*>();
            if (!tree) return;
            QPoint pos(tree->viewport()->width() / 2, tree->viewport()->height() - 4);
            if (!args.trimmed().isEmpty())
            {
                auto row = findRow(args);
                if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
                tree->scrollToItem(row);
                QApplication::processEvents();
                pos = QPoint(tree->columnViewportPosition(0) + tree->columnWidth(0) / 2, tree->visualItemRect(row).center().y());
            }
            QContextMenuEvent e(QContextMenuEvent::Mouse, pos, tree->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(tree->viewport(), &e);
        });
        // treerpress <text prefix>: a right-click on the name of a model-tree row as a hand makes it -- the button goes down and comes up, and then the menu is asked for (`treerclick` is
        // only the menu): what the press does to the selection is what a test of the menu has to see
        a->add("treerpress", [=](const QString& args){
            auto tree = view->scenePanel()->findChild<QTreeWidget*>();
            if (!tree) return;
            auto row = findRow(args.trimmed());
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            tree->scrollToItem(row);
            QApplication::processEvents();
            row = findRow(args.trimmed());
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            const QPoint pos(tree->columnViewportPosition(0) + tree->columnWidth(0) / 2, tree->visualItemRect(row).center().y());
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, tree->viewport()->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(tree->viewport(), &e);
            };
            send(QEvent::MouseButtonPress, Qt::RightButton, Qt::RightButton);
            send(QEvent::MouseButtonRelease, Qt::RightButton, Qt::NoButton);
            QContextMenuEvent e(QContextMenuEvent::Mouse, pos, tree->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(tree->viewport(), &e);
        });
        // typetext <text>: the keys of the text are pressed, one after the other, in the widget that has the keyboard -- as a hand types (the code editor takes them as its own: its brackets,
        // its completion, what it does to the lines round the cursor)
        a->add("typetext", [=](const QString& args){
            QWidget* w = QApplication::focusWidget();
            // (a test window that is not the active one has no keyboard focus: the keys go to the script's editor then, where `cursor` and `seltext` have put the place)
            if (!w) w = script;
            for (const QChar c : args)
            {
                const int key = c.unicode() < 128 ? int(c.toUpper().unicode()) : 0;
                QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, QString(c));
                QApplication::sendEvent(w, &press);
                QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, QString(c));
                QApplication::sendEvent(w, &release);
                QApplication::processEvents();
                if (QWidget* now = QApplication::focusWidget()) w = now;
            }
            std::cerr << "automation: typetext " << args.size() << " keys to " << w->metaObject()->className() << "\n";
        });
        // exportmodel <variable> <mesh|fea|results|field> <path>: the same export as the menus, with the file given
        a->add("exportmodel", [=](const QString& args){
            const QStringList p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 3) { std::cerr << "automation: exportmodel <variable> <kind> <path>\n"; return; }
            exportModelTo(p[0], p[1], p.mid(2).join(' '));
        });
        // treegap <hover|click> <text prefix>: the mouse on the gap above a row of the model tree (a hover lights it up; a click starts a section there)
        a->add("treegap", [=](const QString& args){
            const QString what = args.section(' ', 0, 0);
            // (`moveend` / `clickend`: the circle of the gap after the last row of the tree)
            if (what.endsWith("end"))
            {
                const QPoint at = view->scenePanel()->endGapPoint(this);
                if (at.isNull()) { std::cerr << "automation: no rows\n"; return; }
                QWidget* vp = view->scenePanel()->treeViewport();
                const QPoint pos = vp->mapFrom(this, at);
                auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                    QMouseEvent e(t, pos, vp->mapToGlobal(pos), b, bs, Qt::NoModifier);
                    QApplication::sendEvent(vp, &e);
                    QApplication::processEvents();
                };
                send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
                if (what.startsWith("click"))
                {
                    send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
                    send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
                }
                return;
            }
            auto row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            tree->scrollToItem(row);
            QApplication::processEvents();
            row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            // (the middle of the row: where the circle with the + is; `clickleft` / `moveleft`: the left end of the gap instead, which is not on the circle)
            const bool left = what.endsWith("left");
            QPoint pos(left ? tree->columnViewportPosition(0) + 14 : tree->columnViewportPosition(0) + tree->columnWidth(0) / 2, tree->visualItemRect(row).top() + 1);
            // (`clickcircle` / `movecircle`: exactly on the circle, where the tour's hand goes)
            if (what.endsWith("circle")) pos = tree->viewport()->mapFrom(this, view->scenePanel()->sectionGapPoint(args.section(' ', 1), this));
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, tree->viewport()->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(tree->viewport(), &e);
                QApplication::processEvents();
            };
            send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
            if (what.startsWith("click"))
            {
                send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
                send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
            }
        });
        // placeholderclick: a click on the amber row of the first placeholder (its three dots are selected in the code editor)
        a->add("placeholderclick", [=](const QString&){
            auto* panel = view->scenePanel();
            const QRect r = panel->placeholderRect(this);
            if (r.isEmpty()) { std::cerr << "automation: no placeholder row\n"; return; }
            QWidget* vp = panel->treeViewport();
            const QPoint pos = vp->mapFrom(this, QPoint(r.left() + 60, r.center().y()));
            for (const auto t : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
            {
                QMouseEvent e(t, pos, vp->mapToGlobal(pos), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              t == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(vp, &e);
                QApplication::processEvents();
            }
        });
        // treearrow <hover|click> <text prefix>: the mouse on the arrow at the end of a row (the properties of a result): a hover shows it, a click opens the drawer
        a->add("treearrow", [=](const QString& args){
            const QString what = args.section(' ', 0, 0);
            auto row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            tree->scrollToItem(row);
            QApplication::processEvents();
            row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            // (the mouse over the row shows the tab at the panel's right edge; a click is on the tab)
            const QPoint pos(tree->columnViewportPosition(0) + 60, tree->visualItemRect(row).center().y());
            auto send = [&](QWidget* w, const QPoint& at, QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, at, w->mapToGlobal(at), b, bs, Qt::NoModifier);
                QApplication::sendEvent(w, &e);
                QApplication::processEvents();
            };
            send(tree->viewport(), pos, QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
            auto tab = view->scenePanel()->propertyTab();
            std::cerr << "automation: property tab " << (tab && tab->isVisible() ? "shown" : "NOT shown") << "\n";
            if (what == "click" && tab && tab->isVisible())
            {
                const QPoint at = tab->rect().center();
                send(tab, at, QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
                send(tab, at, QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
            }
        });
        // treearrowdbl <text prefix>: a quick double click on the arrow in front of a row of the model tree (the second click must toggle it again), and
        // whether the row is open after each click
        a->add("treearrowdbl", [=](const QString& prefix){
            auto row = findRow(prefix);
            if (!row) { std::cerr << "automation: no tree row " << prefix.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            tree->scrollToItem(row);
            QApplication::processEvents();
            row = findRow(prefix);
            if (!row) return;
            const QRect r = tree->visualItemRect(row);
            const QPoint pos(r.left() - tree->indentation() / 2, r.center().y());
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, tree->viewport()->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(tree->viewport(), &e);
            };
            const bool before = row->isExpanded();
            send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
            const bool afterFirst = findRow(prefix) ? findRow(prefix)->isExpanded() : before;
            send(QEvent::MouseButtonDblClick, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
            const bool afterSecond = findRow(prefix) ? findRow(prefix)->isExpanded() : afterFirst;
            std::cerr << "automation: arrow double click: open " << before << " -> " << afterFirst << " -> " << afterSecond << "\n";
        });
        // scripthover <line> <col>: the mouse moves over a (0-based) place of the script, as a hand does; the documentation of the name there is
        // on screen a moment later ("scripthover" prints the tooltip's text after 250 ms)
        a->add("scripthover", [=](const QString& args){
            auto sc = editor->scriptWidget();
            const int line = args.section(' ', 0, 0).toInt(), col = args.section(' ', 1, 1).toInt();
            const QTextBlock b = sc->document()->findBlockByNumber(line);
            if (!b.isValid()) { std::cerr << "automation: no line " << line << "\n"; return; }
            QTextCursor c(b);
            c.setPosition(b.position() + col);
            const QPoint at = sc->cursorRect(c).center();
            QMouseEvent move(QEvent::MouseMove, at, sc->viewport()->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(sc->viewport(), &move);
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 250) QApplication::processEvents(QEventLoop::AllEvents, 20);
            std::cerr << "automation: tooltip " << (QToolTip::isVisible() ? "shown" : "NOT shown") << ": "
                      << QToolTip::text().left(120).toStdString() << "\n";
        });
        // sectionarrow: a real click (mouse events) on the arrow in front of the first section of the model tree
        a->add("sectionarrow", [=](const QString&){
            auto scene = view->scenePanel();
            QWidget* vp = scene->treeViewport();
            const QPoint pos = vp->mapFrom(this, scene->sectionArrowPoint(this));
            std::cerr << "automation: section arrow at " << pos.x() << "," << pos.y() << "\n";
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, vp->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(vp, &e);
                QApplication::processEvents();
            };
            send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
        });
        // treeexpand <0|1> <text prefix>: a row of the model tree closed or opened, as the arrow in front of it does
        a->add("treeexpand", [=](const QString& args){
            auto row = findRow(args.section(' ', 1));
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            row->setExpanded(args.section(' ', 0, 0) == "1");
            QApplication::processEvents();
        });
        // folds: the fold headers of the rendered script (0-based line: closed or open, and the last line the fold takes) in the log
        a->add("folds", [=](const QString&){
            Script* s = editor->scriptWidget();
            std::cerr << "automation: folds";
            for (QTextBlock b = s->document()->begin(); b.isValid(); b = b.next())
            {
                int end = 0;
                if (b.isVisible() && s->foldRange(b.blockNumber(), &end))
                    std::cerr << " " << b.blockNumber() << (s->isFolded(b.blockNumber()) ? ":closed" : ":open") << "-" << end;
            }
            std::cerr << std::endl;
        });
        // widgetgeom <objectName>: where a widget is in its parent, and how large it is (a card, for instance)
        a->add("widgetgeom", [=](const QString& name){
            auto w = findChild<QWidget*>(name.trimmed());
            if (!w) { std::cerr << "automation: no widget " << name.toStdString() << "\n"; return; }
            std::cerr << "automation: " << name.trimmed().toStdString() << " visible=" << w->isVisible() << " at " << w->x() << "," << w->y()
                      << " size " << w->width() << "x" << w->height() << "\n";
        });
        // widgetglobal <objectName>: where a widget is on the screen (the top left corner and the size, in the pixels Qt reports, and the device pixel ratio)
        a->add("widgetglobal", [=](const QString& name){
            auto w = findChild<QWidget*>(name.trimmed());
            if (!w) { std::cerr << "automation: no widget " << name.toStdString() << "\n"; return; }
            const QPoint g = w->mapToGlobal(QPoint(0, 0));
            std::cerr << "automation: widgetglobal " << name.trimmed().toStdString() << " visible=" << w->isVisible() << " at " << g.x() << "," << g.y()
                      << " size " << w->width() << "x" << w->height() << " dpr " << w->devicePixelRatioF() << "\n";
        });
        // widgetdrag <objectName> <x0> <y0> <x1> <y1> [ctrl|shift|alt]: the left button pressed at (x0, y0) of a widget, dragged to (x1, y1) and let go, the named key held
        // (in the widget's own coordinates: a card is dragged by its header, resized from its edge)
        a->add("widgetdrag", [=](const QString& args){
            const QStringList p = args.split(' ', Qt::SkipEmptyParts);
            auto w = (p.size() == 5 || p.size() == 6) ? findChild<QWidget*>(p[0]) : nullptr;
            if (!w) { std::cerr << "automation: widgetdrag <objectName> x0 y0 x1 y1 [ctrl|shift|alt]: no widget in " << args.toStdString() << "\n"; return; }
            const Qt::KeyboardModifiers held = p.size() < 6 ? Qt::NoModifier : p[5] == "ctrl" ? Qt::ControlModifier : p[5] == "shift" ? Qt::ShiftModifier : p[5] == "alt" ? Qt::AltModifier : Qt::NoModifier;
            const QPoint from(p[1].toInt(), p[2].toInt()), to(p[3].toInt(), p[4].toInt());
            // (the cursor is where the screen says: the widget moves under it, so its own coordinates are worked out each time)
            const QPoint start = w->mapToGlobal(from);
            auto send = [&](QEvent::Type t, const QPoint& global, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, w->mapFromGlobal(global), global, b, bs, held);
                QApplication::sendEvent(w, &e);
                QApplication::processEvents();
            };
            send(QEvent::MouseMove, start, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 8; ++i) send(QEvent::MouseMove, start + (to - from) * i / 8, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, start + (to - from), Qt::LeftButton, Qt::NoButton);
        });
        // editorrclick <line>: a right-click on a (0-based) line of the script in the text editor
        a->add("editorrclick", [=](const QString& args){
            Script* s = editor->scriptWidget();
            const QTextBlock b = s->document()->findBlockByNumber(args.trimmed().toInt());
            if (!b.isValid()) { std::cerr << "automation: no line " << args.toStdString() << "\n"; return; }
            const QPoint pos = s->cursorRect(QTextCursor(b)).center();
            QContextMenuEvent e(QContextMenuEvent::Mouse, pos, s->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(s->viewport(), &e);
        });
        // selected: what is selected in the model tree (in the order it was selected) and lit up in the viewport
        a->add("selected", [=](const QString&){
            QStringList lines;
            for (int l : view->highlightedLines()) lines << QString::number(l);
            std::cerr << "automation: selected [" << view->scenePanel()->selectionKeys().join(", ").toStdString()
                      << "]  highlighted lines [" << lines.join(", ").toStdString() << "]\n";
        });
        // focuswho: which widget has the keyboard
        a->add("focuswho", [=](const QString&){
            QWidget* w = QApplication::focusWidget();
            std::cerr << "automation: focus is " << (w ? w->metaObject()->className() : "nothing") << " "
                      << (w ? w->objectName().toStdString() : std::string()) << "\n";
        });
        // popup open <path>: hover an entry of the open context menu, so that its submenu opens; popup pick <path>:
        // choose an entry; popup grab <file>: a picture of the window with the menus open.  A path is entry names
        // through the submenus, as "Primitives/New 3D shape/sphere"
        a->add("popup", [=](const QString& args){
            const QString cmd = args.section(' ', 0, 0), rest = args.section(' ', 1).trimmed();
            QMenu* root = nullptr;
            for (QWidget* w : QApplication::topLevelWidgets())
            {
                auto m = qobject_cast<QMenu*>(w);
                if (m && m->isVisible() && !qobject_cast<QMenu*>(m->parentWidget())) root = m;
            }
            if (cmd == "grab")
            {
                QPixmap shot = this->grab();
                QPainter painter(&shot);
                for (QWidget* w : QApplication::topLevelWidgets())
                {
                    // (a menu, and the drawer of a model's properties -- a popup frame of the tree -- as they stand over the window)
                    if ((qobject_cast<QMenu*>(w) || w->objectName() == "PropertyDrawer") && w->isVisible())
                        painter.drawPixmap(this->mapFromGlobal(w->pos()), w->grab());
                }
                painter.end();
                shot.save(rest);
                return;
            }
            if (!root)
            {
                std::cerr << "automation: no context menu is open" << std::endl;
                return;
            }
            if (cmd == "dump")
            {
                // popup dump <file>: every entry of the open context menu and of its submenus, one per line, indented by depth ("-" for a
                // disabled entry, "+" for an enabled one), with the entry's tooltip
                QFile f(rest);
                if (!f.open(QIODevice::WriteOnly)) return;
                std::function<void(QMenu*, int)> walk = [&](QMenu* m, int depth) {
                    for (QAction* act : m->actions())
                    {
                        const QString indent(depth * 2, ' ');
                        if (act->isSeparator()) { f.write((indent + "----\n").toUtf8()); continue; }
                        QString line = indent + (act->isEnabled() ? "+ " : "- ") + act->text().remove('&');
                        if (!act->toolTip().isEmpty() && act->toolTip() != act->text()) line += "    [" + act->toolTip().left(90).replace('\n', ' ') + "]";
                        f.write((line + "\n").toUtf8());
                        if (act->menu()) walk(act->menu(), depth + 1);
                    }
                };
                walk(root, 0);
                return;
            }
            QMenu* menu = root;
            const QStringList path = rest.split('/');
            for (int k = 0; k < path.size(); ++k)
            {
                QAction* found = nullptr;
                for (QAction* act : menu->actions())
                    if (act->text().remove('&') == path[k]) found = act;
                if (!found)
                {
                    std::cerr << "automation: no menu entry " << path[k].toStdString() << " in " << rest.toStdString() << std::endl;
                    return;
                }
                if (k + 1 == path.size() && cmd == "pick")
                {
                    if (!found->isEnabled()) std::cerr << "automation: the entry " << rest.toStdString() << " is disabled" << std::endl;
                    else found->trigger();
                    root->close();
                    return;
                }
                menu->setActiveAction(found);
                if (!found->menu()) return;
                QMenu* parentMenu = menu;
                menu = found->menu();
                if (!menu->isVisible())
                    menu->popup(parentMenu->mapToGlobal(parentMenu->actionGeometry(found).topRight()));
            }
        });
        a->add("legendends", [=](const QString&){
            for (const QString& line : view->legendEndsDump())
                std::cerr << "automation: legend end " << line.toStdString() << std::endl;
        });
        a->add("resultend", [=](const QString& args){
            const bool high = args.trimmed() != "low";
            const QRect r = view->resultEndLabelGlobal(high);
            const QPoint c = mapFromGlobal(r.center());
            std::cerr << "automation: result end " << (high ? "high" : "low") << " " << c.x() << " " << c.y() << " (" << r.width() << " x " << r.height() << ")" << std::endl;
        });
        a->add("cardlegend", [=](const QString& args){
            const QStringList p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 2) return;
            QWidget* card = p[0] == "field" ? static_cast<QWidget*>(view->findChild<FieldPanel*>()) : static_cast<QWidget*>(view->findChild<SectionPanel*>());
            FieldLegend* legend = card ? card->findChild<FieldLegend*>() : nullptr;
            if (!legend || !legend->isVisible()) { std::cerr << "automation: cardlegend: no visible legend of " << p[0].toStdString() << std::endl; return; }
            const int part = p[1] == "low" ? 0 : p[1] == "high" ? 1 : 2;
            const QPoint at = legend->partCentre(part);
            std::cerr << "automation: card legend " << p[0].toStdString() << " " << p[1].toStdString() << " at window " << mapFromGlobal(legend->mapToGlobal(at)).x() << " "
                      << mapFromGlobal(legend->mapToGlobal(at)).y() << std::endl;
            QMouseEvent press(QEvent::MouseButtonPress, at, legend->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(legend, &press);
            QMouseEvent release(QEvent::MouseButtonRelease, at, legend->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(legend, &release);
            QApplication::processEvents();
            if (p.size() > 2)
            {
                QLineEdit* edit = legend->findChild<QLineEdit*>();
                if (!edit || !edit->isVisible()) { std::cerr << "automation: cardlegend: no box opened" << std::endl; return; }
                edit->setText(p[2]);
                QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(edit, &key);
                QApplication::processEvents();
            }
        });
        a->add("viewframe", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 6) { std::cerr << "automation: viewframe <x0> <y0> <z0> <x1> <y1> <z1>" << std::endl; return; }
            view->focusOn(QVector3D(p[0].toFloat(), p[1].toFloat(), p[2].toFloat()), QVector3D(p[3].toFloat(), p[4].toFloat(), p[5].toFloat()), QList<int>());
        });
        // viewzoom <x> <y> <steps> [shift]: turn the mouse wheel over a point of the viewport (positive: in), with Shift held when the fourth word is shift
        a->add("viewzoom", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 3) return;
            const QPoint pos(p[0].toInt(), p[1].toInt());
            const int steps = p[2].toInt();
            const Qt::KeyboardModifiers mods = (p.size() > 3 && p[3] == "shift") ? Qt::ShiftModifier : Qt::NoModifier;
            QMouseEvent move(QEvent::MouseMove, pos, view->mapToGlobal(pos), Qt::NoButton, Qt::NoButton,
                             Qt::NoModifier);
            QApplication::sendEvent(view, &move);
            for (int i = 0; i < std::abs(steps); ++i)
            {
                QWheelEvent w(QPointF(pos), QPointF(view->mapToGlobal(pos)), QPoint(),
                              QPoint(0, steps > 0 ? 120 : -120), Qt::NoButton, mods,
                              Qt::NoScrollPhase, false);
                QApplication::sendEvent(view, &w);
            }
        });
        // viewdrag <x> <y> <dx> <dy>: press the viewport at (x, y), drag by (dx, dy) pixels in
        // steps, release (FielDes's own handles: dragging a surface)
        a->add("viewdrag", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 4) return;
            const QPoint from(p[0].toInt(), p[1].toInt()), d(p[2].toInt(), p[3].toInt());
            auto send = [&](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 10; ++i)
            {
                send(QEvent::MouseMove, from + d * i / 10, Qt::NoButton, Qt::LeftButton);
            }
            send(QEvent::MouseButtonRelease, from + d, Qt::LeftButton, Qt::NoButton);
        });
        // selectsurface <x> <y> [mode angle radius]: what the right-click menu does when confirmed
        a->add("selectsurface", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 2) return;
            if (!view->selectSurfaceAt(QPoint(p[0].toInt(), p[1].toInt()), p.value(2, "flat"),
                                       p.value(3, "10").toDouble(), p.value(4, "0").toDouble()))
            {
                std::cerr << "automation: no shape at " << args.toStdString() << std::endl;
            }
        });
        // feature <x> <y> <corner|edge|edge_point|list>: what the entries of the right-click menu near an edge or a corner do (list: what the menu would offer there, written to the log)
        a->add("feature", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 3) return;
            if (!view->featureAt(QPoint(p[0].toInt(), p[1].toInt()), p[2]))
                std::cerr << "automation: no shape at " << args.toStdString() << std::endl;
        });
        // gizmodrag <kind 0|1|2|4> <axis 0-2> <dx> <dy>: press a part's gizmo (a move arrow, a
        // rotation ring, a scale square or -- with viewshift on -- a plane square, axis = its normal), drag by (dx, dy) pixels in steps, release
        a->add("gizmodrag", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 4) return;
            QPoint from;
            if (!view->gizmoGripPoint(p[0].toInt(), p[1].toInt(), from))
            {
                std::cerr << "automation: no handle " << args.toStdString() << std::endl;
                return;
            }
            const QPoint d(p[2].toInt(), p[3].toInt());
            auto send = [&](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 8; ++i)
            {
                send(QEvent::MouseMove, from + d * i / 8, Qt::NoButton, Qt::LeftButton);
            }
            send(QEvent::MouseButtonRelease, from + d, Qt::LeftButton, Qt::NoButton);
        });
        // gizmopress <kind> <axis>, gizmomove <dx> <dy>, gizmorelease <dx> <dy>: the same drag in pieces (the offsets are from where the handle was pressed), so that a picture
        // can be taken in the middle of it
        auto gizmoFrom = std::make_shared<QPoint>();
        auto gizmoSend = [=](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
            QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
            QApplication::sendEvent(view, &e);
        };
        // gizmogrip <kind> <axis>: where a part of the gizmo is, in the coordinates of the WINDOW (what winmouse takes)
        a->add("gizmogrip", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            QPoint at;
            if (p.size() < 2 || !view->gizmoGripPoint(p[0].toInt(), p[1].toInt(), at)) { std::cerr << "automation: no handle " << args.toStdString() << std::endl; return; }
            const QPoint w = view->mapTo(this, at);
            std::cerr << "automation: gizmogrip " << w.x() << " " << w.y() << std::endl;
        });
        a->add("gizmopress", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            QPoint from;
            if (p.size() < 2 || !view->gizmoGripPoint(p[0].toInt(), p[1].toInt(), from)) { std::cerr << "automation: no handle " << args.toStdString() << std::endl; return; }
            *gizmoFrom = from;
            gizmoSend(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            gizmoSend(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        });
        a->add("gizmomove", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() >= 2) gizmoSend(QEvent::MouseMove, *gizmoFrom + QPoint(p[0].toInt(), p[1].toInt()), Qt::NoButton, Qt::LeftButton);
        });
        a->add("gizmorelease", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() >= 2) gizmoSend(QEvent::MouseButtonRelease, *gizmoFrom + QPoint(p[0].toInt(), p[1].toInt()), Qt::LeftButton, Qt::NoButton);
        });
        // gizmodragpaced <kind> <axis> <dx> <dy> <steps> <frame ms>: the same drag, a move every <frame ms> with the event loop running between them (as a hand moves the mouse), and how
        // late each frame came back -- the time the viewport was busy with something else.  Printed: the whole drag, the worst and the mean lateness
        a->add("gizmodragpaced", [=](const QString& args){
            const auto p = args.split(' ');
            if (p.size() < 6) return;
            QPoint from;
            if (!view->gizmoGripPoint(p[0].toInt(), p[1].toInt(), from))
            {
                std::cerr << "automation: no handle " << args.toStdString() << std::endl;
                return;
            }
            const QPoint d(p[2].toInt(), p[3].toInt());
            const int steps = std::max(1, p[4].toInt()), frame = std::max(1, p[5].toInt());
            auto send = [&](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            QElapsedTimer whole;
            whole.start();
            double worst = 0, sum = 0;
            for (int i = 1; i <= steps; ++i)
            {
                QElapsedTimer one;
                one.start();
                send(QEvent::MouseMove, from + d * i / steps, Qt::NoButton, Qt::LeftButton);
                view->repaint();                                        // (what is drawn now: the frame the mouse move makes)
                QEventLoop loop;
                QTimer::singleShot(frame, &loop, &QEventLoop::quit);
                loop.exec();
                const double late = std::max(0.0, double(one.elapsed()) - frame);
                worst = std::max(worst, late);
                sum += late;
            }
            const qint64 drag = whole.elapsed();
            send(QEvent::MouseButtonRelease, from + d, Qt::LeftButton, Qt::NoButton);
            std::cerr << "automation: paced drag of " << steps << " steps at " << frame << " ms: " << drag << " ms, frames late by at most " << worst
                      << " ms, on average " << sum / steps << " ms" << std::endl;
        });
        // viewshift <on|off>: Shift is held for the gizmo (the squares of the planes instead of the arrows, and the one gold ring that scales all three axes instead of the scale knobs)
        a->add("viewshift", [=](const QString& args){ view->holdShift(args.trimmed() == "on"); });
        // varsteps <line>: the numbers of the var()s on a (0-based) line of the script are set in steps that each move another set
        // of them (Editor::testVarSteps) -- what a drag that moves different numbers of a line at each step writes
        a->add("varsteps", [=](const QString& args){
            std::cerr << "automation: varsteps found " << editor->testVarSteps(args.trimmed().toInt()) << " numbers" << std::endl;
        });
        // fieldarrow <key> <part 1-4> <dx> <dy>: a part of the gizmo of an open viewer's disc (1, 2 the arrows in its plane, 3 the dot in the middle, 4 the arrow
        // along its normal) is taken in the middle and dragged by (dx, dy) pixels in steps
        a->add("fieldarrow", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            QPoint from;
            if (p.size() < 4 || !view->fieldGripPoint(p[0], p[1].toInt(), from))
            {
                std::cerr << "automation: no field arrow " << args.toStdString() << std::endl;
                return;
            }
            const QPoint d(p[2].toInt(), p[3].toInt());
            auto send = [&](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 8; ++i) send(QEvent::MouseMove, from + d * i / 8, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, from + d, Qt::LeftButton, Qt::NoButton);
        });
        // fielddrag <key> <dx> <dy> [steps]: the icon of a field (a variable's name, or line:N) is taken by the mouse, dragged by (dx, dy) pixels in
        // steps, and let go (the viewer of the field goes with it, if it is open); fieldclick <key>: a click on the icon
        a->add("fielddrag", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            QPoint from;
            if (p.size() < 3 || !view->fieldIconPoint(p[0], from))
            {
                std::cerr << "automation: no field icon " << args.toStdString() << std::endl;
                return;
            }
            const QPoint d(p[1].toInt(), p[2].toInt());
            const int steps = p.size() > 3 ? std::max(1, p[3].toInt()) : 8;
            auto send = [&](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= steps; ++i) send(QEvent::MouseMove, from + d * i / steps, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, from + d, Qt::LeftButton, Qt::NoButton);
        });
        // dotclick <n> [dx dy]: a click on the dot of the n-th point (0-based, in the order the viewport holds them); dotdrag <n> <dx> <dy>: the dot is taken
        // and dragged by (dx, dy) pixels in steps (the point must be selected for its gizmo to take the drag); dotstate: says where the dots are
        auto dotPoint = [=](int n, QPoint& at) {
            int i = 0;
            for (Shape* s : view->allShapes())
            {
                QVector3D p;
                if (!s->isPoint() || !s->dotPosition(p)) continue;
                if (i++ == n) { at = view->screenPoint(p); return true; }
            }
            return false;
        };
        a->add("dotclick", [=](const QString& args){
            QPoint at;
            if (!dotPoint(args.section(' ', 0, 0).toInt(), at)) { std::cerr << "automation: no dot " << args.toStdString() << std::endl; return; }
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, at, view->mapToGlobal(at), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
        });
        a->add("dotdblclick", [=](const QString& args){
            QPoint at;
            if (!dotPoint(args.section(' ', 0, 0).toInt(), at)) { std::cerr << "automation: no dot " << args.toStdString() << std::endl; return; }
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, at, view->mapToGlobal(at), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
            send(QEvent::MouseButtonDblClick, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
        });
        a->add("dotdrag", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            QPoint from;
            if (p.size() < 3 || !dotPoint(p[0].toInt(), from)) { std::cerr << "automation: no dot " << args.toStdString() << std::endl; return; }
            const QPoint d(p[1].toInt(), p[2].toInt());
            auto send = [&](QEvent::Type t, QPoint pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, view->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 8; ++i) send(QEvent::MouseMove, from + d * i / 8, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, from + d, Qt::LeftButton, Qt::NoButton);
        });
        // createprimitive <name>: the menu's "New <name>", made at the origin (the way the right-click menu of the viewport makes it)
        a->add("createprimitive", [=](const QString& name){
            view->scenePanel()->createFromMenu("primitive", name.trimmed(), QVector3D(0, 0, 0), 5.0, -1, -1);
        });
        // workplane <open|close|new|face|fromview|state|offset N|options grid snap points [step]>: the work plane, as its keys and its card drive it
        a->add("workplane", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            const QString what = p.value(0);
            if (what == "open") view->setWorkPlaneOpen(true);
            else if (what == "close") view->setWorkPlaneOpen(false);
            else if (what == "new") view->newWorkPlane();
            else if (what == "face") view->faceWorkPlane();
            else if (what == "fromview") view->workPlaneFromView();
            else if (what == "offset") view->setWorkPlaneOffset(p.value(1).toFloat());
            else if (what == "mode") view->setWorkPlaneMode(p.value(1).toInt());
            else if (what == "set" && p.size() >= 10)
                view->setWorkPlaneFrame(QVector3D(p[1].toFloat(), p[2].toFloat(), p[3].toFloat()), QVector3D(p[4].toFloat(), p[5].toFloat(), p[6].toFloat()),
                                        QVector3D(p[7].toFloat(), p[8].toFloat(), p[9].toFloat()));
            else if (what == "cycle") view->cycleWorkPlaneMode();
            else if (what == "place") view->placeAt(QPoint(p.value(1).toInt(), p.value(2).toInt()));
            else if (what == "finish") view->finishPlacement(p.value(1) == "close");
            else if (what == "undo") view->undoPlacedPoint();
            else if (what == "cancel") view->cancelPlacement();
            else if (what == "options")
                view->setWorkPlaneOptions(p.value(1) != "0", p.value(2) != "0", p.value(3) != "0", p.value(4).toFloat());
            const WorkPlane& w = view->workPlane();
            const QVector3D n = w.normal(), o = w.origin(), toward = view->towardViewer();
            std::cerr << "automation: workplane exists " << w.exists << " open " << w.open << " origin " << o.x() << "," << o.y() << "," << o.z()
                      << " u " << w.u.x() << "," << w.u.y() << "," << w.u.z() << " v " << w.v.x() << "," << w.v.y() << "," << w.v.z()
                      << " normal " << n.x() << "," << n.y() << "," << n.z() << " facing " << QVector3D::dotProduct(n, toward)
                      << " mode " << w.mode << " placed " << view->placedCount() << " grid " << w.grid << " snap " << w.snap << " snapPoints " << w.snapPoints << " step " << view->workPlaneStep()
                      << std::endl;
        });
        // symmetry <use|stop|toggle|kind N|count N|axis N|angle D|centre X Y Z|centrefrom N|images X Y Z|state>: the symmetry that is selected, as its card and its key drive
        // it; it says what it is now
        a->add("symmetry", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            const QString what = p.value(0);
            auto vec = [&](int i) { return QVector3D(p.value(i).toFloat(), p.value(i + 1).toFloat(), p.value(i + 2).toFloat()); };
            if (what == "use") view->setSymmetryInUse(true);
            else if (what == "stop") view->setSymmetryInUse(false);
            else if (what == "toggle") view->toggleSymmetry();
            else if (what == "kind") view->setSymmetryKind(p.value(1).toInt());
            else if (what == "count") view->setSymmetryCount(p.value(1).toInt());
            else if (what == "axis") view->setSymmetryAxis(p.value(1).toInt());
            else if (what == "angle") view->setSymmetryAngle(p.value(1).toFloat());
            else if (what == "centre" && p.size() >= 4) view->setSymmetryCentre(vec(1));
            else if (what == "centrefrom") view->setSymmetryCentreFrom(p.value(1).toInt());
            const Symmetry& s = view->symmetry();
            std::cerr << "automation: symmetry exists " << view->symmetryExists() << " inuse " << view->symmetryInUse() << " name " << view->scenePanel()->activeSymmetryName().toStdString()
                      << " kind " << s.kind << " count " << s.count << " centre " << s.centre.x() << "," << s.centre.y() << "," << s.centre.z()
                      << " axis " << s.c.x() << "," << s.c.y() << "," << s.c.z() << " first " << s.a.x() << "," << s.a.y() << "," << s.a.z() << " angle " << s.angleOfFirst()
                      << " planes " << s.planeNormals().size() << " images " << view->symmetryImageCount() << std::endl;
            if (what == "images")
            {
                for (const QVector3D& q : view->imagesOf(vec(1)))
                    std::cerr << "automation: image " << q.x() << " " << q.y() << " " << q.z() << std::endl;
            }
        });
        // save2d <file>: the 2D plot that is shown (the section card's or the field viewer's) as an image file, what its menu "Save as image..." writes after the dialog; says whether it was saved
        a->add("save2d", [=](const QString& path){
            bool done = false, found = false;
            for (FieldView* v : view->findChildren<FieldView*>())
            {
                if (!v->isVisibleTo(view)) continue;
                found = true;
                done = v->saveImage(path.trimmed());
                break;
            }
            std::cerr << "automation: save2d " << (found ? (done ? "saved " : "FAILED ") : "no plot shown ") << path.trimmed().toStdString() << std::endl;
        });
        // createat <name> <x> <y>: a new model made at that place of the viewport, as the menu of empty space makes it (on the work plane while its view is open)
        a->add("createat", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 3) return;
            view->createAt(p[0], QPoint(p[1].toInt(), p[2].toInt()));
        });
        // hovertarget <x> <y>: what the viewport has under that place (viewport coordinates) for a pull of a surface, as it is now
        a->add("hovertarget", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 2) return;
            std::cerr << "automation: hover " << view->hoverDescription(QPoint(p[0].toInt(), p[1].toInt())).toStdString() << std::endl;
        });
        a->add("dotstate", [=](const QString&){
            int i = 0;
            for (Shape* s : view->allShapes())
            {
                QVector3D p;
                if (!s->isPoint()) continue;
                const bool has = s->dotPosition(p);
                const QPoint at = has ? view->screenPoint(p) : QPoint(-1, -1);
                std::cerr << "automation: dot " << i++ << " line " << s->sourceLine() << " selected " << s->isSelected() << " locked " << s->isLocked()
                          << " gizmo " << s->hasGizmo() << " style " << s->pointStyle() << " at " << at.x() << "," << at.y() << " (" << (has ? p.x() : 0) << ", " << (has ? p.y() : 0) << ", "
                          << (has ? p.z() : 0) << ")" << std::endl;
            }
        });
        // duplicate <copy|link>: Shift+D (a copy of the selected models) or Ctrl+D (a linked copy of them), as the viewport's keys do
        a->add("duplicate", [=](const QString& args){
            if (args.trimmed() == "link") view->scenePanel()->duplicateLinkedSelected();
            else view->scenePanel()->duplicateSelected();
        });
        // outlinestate: what each shape has of the blue outline (its flags, and how many lines it has)
        a->add("outlinestate", [=](const QString&){
            for (Shape* s : view->allShapes())
            {
                if (s->isPoint()) continue;
                size_t points = 0;
                for (const auto& line : s->outlines()) points += line.size();
                std::cerr << "automation: outline line " << s->sourceLine() << " flat " << s->isFlat() << " curve " << s->isCurve() << " face " << s->isFace()
                          << " editable " << s->isEditable() << " editline " << s->editLine() << " reversed " << s->editReversed() << " selected " << s->isSelected() << " lines "
                          << s->outlines().size() << " points " << points << std::endl;
            }
        });
        a->add("fieldclick", [=](const QString& args){
            QPoint at;
            if (!view->fieldIconPoint(args.trimmed(), at)) { std::cerr << "automation: no field icon " << args.toStdString() << std::endl; return; }
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, at, view->mapToGlobal(at), b, bs, Qt::NoModifier);
                QApplication::sendEvent(view, &e);
            };
            send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
            send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
        });
        // menu <title>: open a menu of the menu bar (grabpopups then shows it); closemenus closes it
        a->add("menu", [=](const QString& title){
            for (auto act : menuBar()->actions())
            {
                QString t = act->text();
                t.remove('&');
                if (t == title.trimmed() && act->menu())
                {
                    act->menu()->popup(menuBar()->mapToGlobal(menuBar()->actionGeometry(act).bottomLeft()));
                    return;
                }
            }
            std::cerr << "automation: no menu " << title.toStdString() << std::endl;
        });
        a->add("closemenus", [=](const QString&){
            while (auto m = QApplication::activePopupWidget()) m->close();
        });
        a->add("viewkey", [=](const QString& args){
            const QString name = args.trimmed();
            int key = 0;
            if (name.compare("Escape", Qt::CaseInsensitive) == 0 || name.compare("Esc", Qt::CaseInsensitive) == 0) key = Qt::Key_Escape;
            else if (name.compare("Delete", Qt::CaseInsensitive) == 0) key = Qt::Key_Delete;
            else if (name.compare("Return", Qt::CaseInsensitive) == 0 || name.compare("Enter", Qt::CaseInsensitive) == 0) key = Qt::Key_Return;
            else if (name.size() == 1) key = int(name[0].toUpper().unicode());
            if (!key) { std::cerr << "automation: viewkey: no key called " << name.toStdString() << std::endl; return; }
            view->setFocus();
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
            QApplication::sendEvent(view, &press);
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
            QApplication::sendEvent(view, &release);
            std::cerr << "automation: viewkey " << name.toStdString() << " sent to the viewport" << std::endl;
        });
        a->add("focuskey", [=](const QString& args){
            QWidget* w = QApplication::focusWidget();
            if (!w) { std::cerr << "automation: focuskey: no widget has the keyboard" << std::endl; return; }
            const QString name = args.trimmed();
            int key = 0;
            if (name.compare("Escape", Qt::CaseInsensitive) == 0 || name.compare("Esc", Qt::CaseInsensitive) == 0) key = Qt::Key_Escape;
            else if (name.compare("Return", Qt::CaseInsensitive) == 0 || name.compare("Enter", Qt::CaseInsensitive) == 0) key = Qt::Key_Return;
            else if (name.compare("Tab", Qt::CaseInsensitive) == 0) key = Qt::Key_Tab;
            else if (name.size() == 1) key = int(name[0].toUpper().unicode());
            if (!key) { std::cerr << "automation: focuskey: no key called " << name.toStdString() << std::endl; return; }
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
            QApplication::sendEvent(w, &press);
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
            QApplication::sendEvent(w, &release);
            std::cerr << "automation: focuskey " << name.toStdString() << " sent to " << w->metaObject()->className() << std::endl;
        });
        a->add("bbox", [=](const QString& args){
            view->showBBox(args.trimmed().toLower() != "off");
        });
        a->add("viewsize", [=](const QString&){
            std::cerr << "automation: view " << view->width() << "x" << view->height() << "\n";
        });
        // screenpoint <x> <y> <z>: where a place of the model is in the viewport (its own pixels), for a test that presses it
        a->add("screenpoint", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 3) return;
            const QPoint at = view->screenPoint(QVector3D(p[0].toFloat(), p[1].toFloat(), p[2].toFloat()));
            std::cerr << "automation: screenpoint " << at.x() << " " << at.y() << std::endl;
        });
        // undo / redo: the script's own undo, as Ctrl+Z and Ctrl+Y do in the editor
        a->add("undo", [=](const QString&){ editor->undo(); });
        a->add("redo", [=](const QString&){ editor->redo(); });
        // delete: the D key of the viewport (the selected models are deleted)
        a->add("delete", [=](const QString&){ view->scenePanel()->deleteSelected(); });
        // key <sequence>: the action that has this shortcut (Ctrl+E, F7 ...) is triggered, as the key does it, when exactly one action owns the sequence and it is enabled; the log says which actions
        // own it (two would make the key ambiguous: neither would run)
        a->add("key", [=](const QString& args){
            const QKeySequence seq(args.trimmed(), QKeySequence::PortableText);
            QList<QAction*> owners;
            for (QAction* act : findChildren<QAction*>())
                if (act->shortcuts().contains(seq) && !owners.contains(act)) owners << act;
            for (QAction* act : view->actions())
                if (act->shortcuts().contains(seq) && !owners.contains(act)) owners << act;
            std::cerr << "automation: key " << args.trimmed().toStdString() << " is owned by " << owners.size() << " action(s):";
            for (QAction* act : owners) std::cerr << " '" << act->text().toStdString() << "'" << (act->isEnabled() ? "" : " (disabled)");
            std::cerr << std::endl;
            if (owners.size() == 1 && owners[0]->isEnabled()) owners[0]->trigger();
        });
        a->add("new", [=](const QString&){
            editor->setScript(QString());
            editor->setModified(false);
        });
        // treedump <file>: appends the model tree's top-level rows (their names) and the number of shapes the viewport
        // holds; open <file>: opens a script as the Open menu does
        // treescroll: the vertical scroll of the model tree, for a test that it stays where it was
        a->add("treescroll", [=](const QString&){
            std::cerr << "automation: treescroll " << view->scenePanel()->treeScroll() << "\n";
        });
        // treestate <file>: the models' rows with the lines they are on, whether they are shown / locked / cached and what their buttons
        // show (appended, with the time since the start in ms)
        a->add("treestate", [=](const QString& path){
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) return;
            static QElapsedTimer clock;
            if (!clock.isValid()) clock.start();
            f.write(QString("== %1 ms\n%2").arg(clock.elapsed()).arg(view->scenePanel()->dumpState()).toUtf8());
        });
        // treeshift <delta>: the rows' lines that show and hide the models move by delta, the script stays (rows that are of another text)
        // (`treeshift <delta> blocks`: the lines of the lock / handles / cache statements instead)
        a->add("treeshift", [=](const QString& args){
            const QStringList p = args.split(' ', Qt::SkipEmptyParts);
            if (!p.isEmpty()) view->scenePanel()->debugShiftLines(p[0].toInt(), p.size() > 1 && p[1] == "blocks");
        });
        a->add("treedump", [=](const QString& path){
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) return;
            QString text = QString("-- viewport shapes: %1\n").arg(view->shapeCount());
            text += view->scenePanel()->dumpRows();
            f.write(text.toUtf8());
        });
        // treedrop <source prefix> > <target prefix> > <above|on|below|end> [ctrl] [hold]: drag a row of the model tree and drop it
        // (`hold`: the button stays down until `treerelease`)
        // (the mouse events of a hand -- press, moves, release -- sent to the tree, so the code that runs is the one the real
        // mouse runs); `ctrl`: with Ctrl held, which makes the drop a copy (a reference).  A row may be named `model@statement`:
        // the row of that model under that statement, a shadow too
        // (a drag held with `hold`: where the mouse is, for treerelease)
        auto heldDrag = std::make_shared<QPair<QPoint, Qt::KeyboardModifiers>>();
        a->add("treerelease", [=](const QString&){
            QWidget* vp = view->scenePanel()->treeViewport();
            QMouseEvent e(QEvent::MouseButtonRelease, heldDrag->first, vp->mapToGlobal(heldDrag->first), Qt::LeftButton,
                          Qt::NoButton, heldDrag->second);
            QApplication::sendEvent(vp, &e);
            QApplication::processEvents();
        });
        // treejitter <text prefix>: the left button pressed on a row of the model tree, the mouse moved by two pixels (a hand's tremor: not
        // a drag) and the button let go -- says how many rows are selected after the press, after the move and after the release (a selection
        // of several must stay as it is until the button comes up; the click then selects the row alone)
        a->add("treejitter", [=](const QString& args){
            auto row = findRow(args.trimmed());
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto tree = row->treeWidget();
            QWidget* vp = view->scenePanel()->treeViewport();
            tree->scrollToItem(row);
            QApplication::processEvents();
            const QPoint from(60, tree->visualItemRect(row).center().y());
            auto send = [&](QEvent::Type t, const QPoint& pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, vp->mapToGlobal(pos), b, bs, Qt::NoModifier);
                QApplication::sendEvent(vp, &e);
                QApplication::processEvents();
            };
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            const int afterPress = tree->selectedItems().size();
            send(QEvent::MouseMove, from + QPoint(2, 1), Qt::NoButton, Qt::LeftButton);
            const int afterMove = tree->selectedItems().size();
            send(QEvent::MouseMove, from + QPoint(-1, 2), Qt::NoButton, Qt::LeftButton);
            const int afterSecond = tree->selectedItems().size();
            send(QEvent::MouseButtonRelease, from, Qt::LeftButton, Qt::NoButton);
            std::cerr << "automation: treejitter selected rows: after the press " << afterPress << ", after a move " << afterMove
                      << ", after another " << afterSecond << ", after the release " << tree->selectedItems().size() << "\n";
        });
        a->add("treedrop", [=](const QString& args){
            const QStringList p = args.split('>');
            if (p.size() < 3) { std::cerr << "automation: treedrop <source> > <target> > <above|on|below|end> [ctrl]\n"; return; }
            auto src = findRow(p[0].trimmed());
            const QStringList words = p[2].trimmed().split(' ', Qt::SkipEmptyParts);
            const QString where = words.value(0);
            Qt::KeyboardModifiers mods = Qt::NoModifier;
            bool hold = false;
            for (int k = 1; k < words.size(); ++k)
            {
                if (words[k] == "ctrl") mods |= Qt::ControlModifier;
                else if (words[k] == "hold") hold = true;
                else { std::cerr << "automation: treedrop: unknown word " << words[k].toStdString() << "\n"; return; }
            }
            auto dst = where == "end" ? nullptr : findRow(p[1].trimmed());
            if (!src || (!dst && where != "end")) { std::cerr << "automation: no tree row in " << args.toStdString() << "\n"; return; }
            auto tree = src->treeWidget();
            auto scene = view->scenePanel();
            QWidget* vp = scene->treeViewport();
            auto send = [&](QEvent::Type t, const QPoint& pos, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, pos, vp->mapToGlobal(pos), b, bs, mods);
                QApplication::sendEvent(vp, &e);
                QApplication::processEvents();
            };
            tree->scrollToItem(src);
            QApplication::processEvents();
            const auto again = findRow(p[0].trimmed());
            if (!again) { std::cerr << "automation: the tree row is gone: " << args.toStdString() << "\n"; return; }
            const QPoint from(60, tree->visualItemRect(again).center().y());
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            QPoint to(8, vp->height() - 2);
            if (dst)
            {
                // (the press is made first, on the row as it is; a target that is further off is scrolled to while the button is down, as the tree scrolls when the mouse is held at its edge --
                // scrolling before the press moved the rows, and the press fell on another one)
                if (!(dst = findRow(p[1].trimmed()))) { std::cerr << "automation: the tree row is gone: " << args.toStdString() << "\n"; return; }
                tree->scrollToItem(dst);
                QApplication::processEvents();
                if (!(dst = findRow(p[1].trimmed()))) { std::cerr << "automation: the tree row is gone: " << args.toStdString() << "\n"; return; }
                const QRect r = tree->visualItemRect(dst);
                to = QPoint(60, where == "above" ? r.top() + r.height() / 8 : where == "below" ? r.bottom() - r.height() / 8
                                                                                              : r.center().y());
            }
            for (int i = 1; i <= 8; ++i)
                send(QEvent::MouseMove, from + (to - from) * i / 8, Qt::NoButton, Qt::LeftButton);
            std::cerr << "automation: dragging " << (scene->dragging() ? "yes" : "no") << " at " << where.toStdString() << "\n";
            if (hold)
            {
                // (the button stays down: a grab shows the drag as it is; treerelease lets go)
                *heldDrag = qMakePair(to, mods);
                return;
            }
            if (qEnvironmentVariableIsSet("FIELDES_SHOW_DIALOGS"))
            {
                // (a question may be asked by the drop: the mouse is let go from the event loop, so that the test goes on)
                QTimer::singleShot(50, vp, [=] {
                    QMouseEvent e(QEvent::MouseButtonRelease, to, vp->mapToGlobal(to), Qt::LeftButton, Qt::NoButton, mods);
                    QApplication::sendEvent(vp, &e);
                });
                return;
            }
            send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        });
        // blocksfolder <path>: Settings > Blocks folder, chosen (empty: the default one)
        a->add("blocksfolder", [=](const QString& path){ setBlocksFolder(path.trimmed()); });        a->add("open", [=](const QString& path){
            view->setProperty("scriptRunsFinished", 0);          // (waitrender after this waits for the run of the file that is opened here)
            if (loadFile(path)) setFilename(path);
        });
        // (the editor of a name in the tree: the field that has the keyboard, else the one that is open in the tree -- a window that
        // is not the active one has no keyboard focus, and a test must not depend on that)
        auto nameEditor = [=]() -> QLineEdit* {
            auto f = qobject_cast<QLineEdit*>(QApplication::focusWidget());
            if (f && !f->property("fn").isValid()) return f;
            for (auto e : view->scenePanel()->treeViewport()->findChildren<QLineEdit*>())
                if (e->isVisible() && !e->property("fn").isValid()) return e;
            return nullptr;
        };
        // nameeditor [text]: say what the editor of a name in the tree holds (or that none is open); with a text, type it into it a key at a time
        a->add("nameeditor", [=](const QString& text){
            auto f = nameEditor();
            if (!f) { std::cerr << "automation: no name editor is open\n"; return; }
            std::cerr << "automation: name editor holds '" << f->text().toStdString() << "', selected '" << f->selectedText().toStdString() << "'\n";
            if (text.trimmed().isEmpty()) return;
            f->selectAll();
            for (const QChar c : text.trimmed())
            {
                auto g = nameEditor();
                if (!g) { std::cerr << "automation: the name editor was lost\n"; return; }
                QKeyEvent key(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
                QApplication::sendEvent(g, &key);
                QApplication::processEvents();
            }
            if (auto g = nameEditor()) std::cerr << "automation: name editor now holds '" << g->text().toStdString() << "'\n";
        });
        // renamekey <enter|esc>: the key on the name editor that is open (after treerename ... typeonly)
        a->add("renamekey", [=](const QString& what){
            auto f = nameEditor();
            if (!f) { std::cerr << "automation: no name editor is open\n"; return; }
            const int key = what.trimmed() == "esc" ? Qt::Key_Escape : Qt::Key_Return;
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier), release(QEvent::KeyRelease, key, Qt::NoModifier);
            QApplication::sendEvent(f, &press);
            QApplication::sendEvent(f, &release);
            QApplication::processEvents();
        });
        // treerename <row prefix> > <new name> [esc|f2]: double-click the name of a row (or select it and press F2), type the new name, Enter
        // (or Esc)
        a->add("treerename", [=](const QString& args){
            const QStringList p = args.split('>');
            if (p.size() < 2) { std::cerr << "automation: treerename <row> > <new name> [esc|f2]\n"; return; }
            auto row = findRow(p[0].trimmed());
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            const QString newName = p[1].trimmed().section(' ', 0, 0);
            const QString how = p[1].trimmed().section(' ', 1, 1);
            auto tree = row->treeWidget();
            QWidget* vp = view->scenePanel()->treeViewport();
            tree->scrollToItem(row);
            QApplication::processEvents();
            const QPoint at(70, tree->visualItemRect(row).center().y());
            auto send = [&](QEvent::Type t, Qt::MouseButton b, Qt::MouseButtons bs) {
                QMouseEvent e(t, at, vp->mapToGlobal(at), b, bs, Qt::NoModifier);
                QApplication::sendEvent(vp, &e);
                QApplication::processEvents();
            };
            if (how == "f2")
            {
                tree->setCurrentItem(row);
                tree->setFocus();
                QKeyEvent press(QEvent::KeyPress, Qt::Key_F2, Qt::NoModifier), release(QEvent::KeyRelease, Qt::Key_F2, Qt::NoModifier);
                QApplication::sendEvent(tree, &press);
                QApplication::sendEvent(tree, &release);
            }
            else
            {
                send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
                send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
                send(QEvent::MouseButtonDblClick, Qt::LeftButton, Qt::LeftButton);
                send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
            }
            QApplication::processEvents();
            auto field = nameEditor();
            if (!field) { std::cerr << "automation: no name editor opened\n"; return; }
            std::cerr << "automation: name editor opened on '" << field->text().toStdString() << "'\n";
            // (type | typeonly: the name is typed a key at a time, as a hand does -- the script follows every key, and the editor is
            // built again under the hand; typeonly leaves it open, for a dump of the script before Enter or Esc)
            if (how == "type" || how == "typeonly")
            {
                field->selectAll();
                for (const QChar c : newName)
                {
                    auto f = nameEditor();
                    if (!f) { std::cerr << "automation: the name editor was lost\n"; return; }
                    QKeyEvent key(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
                    QApplication::sendEvent(f, &key);
                    QApplication::processEvents();
                }
                if (how == "typeonly") return;
                if (auto f = nameEditor()) field = f;
            }
            else field->setText(newName);
            const int key = how == "esc" ? Qt::Key_Escape : Qt::Key_Return;
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier), release(QEvent::KeyRelease, key, Qt::NoModifier);
            QApplication::sendEvent(field, &press);
            QApplication::sendEvent(field, &release);
            QApplication::processEvents();
        });
        // rowpos <row>: where the row is, in the coordinates of a grab of the window (for the tests that use the real mouse)
        a->add("rowpos", [=](const QString& args){
            auto row = findRow(args.trimmed());
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            auto scene = view->scenePanel();
            QWidget* vp = scene->treeViewport();
            auto tree = row->treeWidget();
            tree->scrollToItem(row);
            QApplication::processEvents();
            const QRect r = tree->visualItemRect(row);
            const QPoint p = vp->mapTo(this, QPoint(70, r.center().y()));
            std::cerr << "automation: rowpos " << args.trimmed().toStdString() << " " << p.x() << " " << p.y() << "\n";
        });
        a->add("treedbl", [=](const QString& args){
            auto row = findRow(args);
            if (!row) { std::cerr << "automation: no tree row " << args.toStdString() << "\n"; return; }
            emit row->treeWidget()->itemDoubleClicked(row, 0);
        });
        a->add("grabwidget", [=](const QString& args){
            // grabwidget <objectName> <file>
            const auto name = args.section(' ', 0, 0);
            const auto path = args.section(' ', 1);
            for (auto w : QApplication::topLevelWidgets())
            {
                if (w->objectName() == name && w->isVisible())
                {
                    w->grab().save(path);
                    return;
                }
                if (auto c = w->findChild<QWidget*>(name))
                {
                    c->grab().save(path);
                    return;
                }
            }
        });
        a->add("grabpopups", [=](const QString& path){
            // Composite every visible top-level window (popups, dialogs)
            // over the main window, at their screen positions
            QPixmap base = grab();
            QPainter painter(&base);
            for (auto w : QApplication::topLevelWidgets())
            {
                if (w != this && w->isVisible())
                {
                    painter.drawPixmap(mapFromGlobal(w->mapToGlobal(QPoint(0, 0))), w->grab());
                }
            }
            painter.end();
            base.save(path);
        });
        // grabmenus <file>: the open context menu and the submenus that are open, as one picture
        a->add("grabmenus", [=](const QString& path){
            QRect all;
            QList<QMenu*> menus;
            for (QWidget* w : QApplication::topLevelWidgets())
            {
                auto m = qobject_cast<QMenu*>(w);
                if (m && m->isVisible())
                {
                    menus << m;
                    all = all.united(QRect(m->pos(), m->size()));
                }
            }
            if (menus.isEmpty()) return;
            QPixmap shot(all.size());
            shot.fill(Qt::transparent);
            QPainter painter(&shot);
            for (auto m : menus) painter.drawPixmap(m->pos() - all.topLeft(), m->grab());
            painter.end();
            shot.save(path);
        });
        // grabcrop <x> <y> <width> <height> <file>: a part of the window
        a->add("grabcrop", [=](const QString& args){
            const auto p = args.split(' ', Qt::SkipEmptyParts);
            if (p.size() < 5) return;
            grab(QRect(p[0].toInt(), p[1].toInt(), p[2].toInt(), p[3].toInt())).save(p.mid(4).join(' '));
        });
        if (a->load(automation_file))
        {
            QTimer::singleShot(1500, a, &Automation::start);
        }
    }
}

////////////////////////////////////////////////////////////////////////////////

bool Window::openFile(const QString& name)
{
    // An app is not opened for editing: its form opens in a window of its own (a program of its own, so that it sits beside this one)
    if (name.endsWith(".fieldesapp", Qt::CaseInsensitive))
    {
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {name});
        return true;
    }
    CHECK_UNSAVED();

    if (openImported(name)) return true;
    if (loadFile(name))
    {
        setFilename(name);
        return true;
    }
    emit(setAutoload(false));
    return false;
}

bool Window::openImported(const QString& path)
{
    static const QStringList kinds{"step", "stp", "stl", "obj", "ply", "3mf", "glb", "gltf", "fbx", "off", "dxf"};
    const QFileInfo model(path);
    if (!kinds.contains(model.suffix().toLower())) return false;
    if (!model.exists())
    {
        QMessageBox m(this);
        m.setText(T("Failed to open file"));
        m.setInformativeText(T("<code>%1</code><br>does not exist").arg(path));
        m.addButton(QMessageBox::Ok);
        m.setIcon(QMessageBox::Critical);
        m.exec();
        return true;                                    // (it was a model: there is nothing else to try)
    }
    onNew();
    importModel(model.absoluteFilePath());
    const QString stem = model.absolutePath() + "/" + model.completeBaseName();
    QString target = stem + ".py";
    for (int n = 2; QFileInfo::exists(target); ++n) target = QString("%1_%2.py").arg(stem).arg(n);
    if (QFileInfo(model.absolutePath()).isWritable() && saveFile(target)) setFilename(target);
    return true;
}

bool Window::onOpen(bool)
{
    CHECK_UNSAVED();

    QString f = QFileDialog::getOpenFileName(this, T("Open"),
            FileMemory::start("open", workingDirectory()), T("FielDes scripts (*.py);;Any files (*)"));
    if (!f.isEmpty())
    {
        FileMemory::remember("open", f);
        return openFile(f);
    }
    return false;
}

bool Window::onOpenExample(bool)
{
    CHECK_UNSAVED();

    const QString dir = QDir(QCoreApplication::applicationDirPath()).filePath("examples");
    if (!QDir(dir).exists())
    {
        QMessageBox m(this);
        m.setText(T("The examples folder was not found"));
        m.setInformativeText(T("The examples are the files of the folder <code>examples</code> next to the program, and there is none at<br><code>%1</code>")
                                 .arg(QDir::toNativeSeparators(dir)));
        m.addButton(QMessageBox::Ok);
        m.setIcon(QMessageBox::Information);
        m.exec();
        return false;
    }
    const QString f = FileMemory::remember("open-example", QFileDialog::getOpenFileName(this, T("Open an example"), FileMemory::start("open-example", dir), T("FielDes examples (*.py);;Any files (*)")));
    return f.isEmpty() ? false : openFile(f);
}

bool Window::onOpenViewer(bool)
{
    auto result = onOpen();
    if (result)
    {
        emit(setAutoload(true));
    }
    return result;
}

bool Window::onRevert(bool)
{
    CHECK_UNSAVED();
    Q_ASSERT(!filename.isEmpty());
    return loadFile(filename);
}

bool Window::loadFile(QString f, bool reload)
{
    QFile file(f);
    if (!file.open(QIODevice::ReadOnly))
    {
        QMessageBox m(this);
        m.setText(T("Failed to open file"));
        m.setInformativeText(T("<code>%1</code><br>does not exist").arg(f));
        m.addButton(QMessageBox::Ok);
        m.setIcon(QMessageBox::Critical);
        m.setWindowModality(Qt::WindowModal);
        m.exec();
        return false;
    }
    else
    {
        editor->setScript(file.readAll(), reload, f);
        editor->setModified(false);
        editor->guessLanguage(QFileInfo(file.fileName()).suffix().toLower());
        return true;
    }
}

////////////////////////////////////////////////////////////////////////////////

void Window::onAutoLoad(const QString&)
{
    if (QFile(filename).open(QIODevice::ReadOnly))
    {
        if (autoreload)
        {
            Q_ASSERT(!filename.isEmpty());
            loadFile(filename, true);
        }

        // Some editors don't edit but replace the file so the watcher thinks
        // the file was deleted and the signal is only sent once.
        // Re-watching the file is mandatory for those cases.
        if (QFile::exists(filename)) {
            watcher.addPath(filename);
        }
    }
    else // File was deleted. Waiting for new file
    {
        watcher.addPath(QFileInfo(filename).path());
    }
}

////////////////////////////////////////////////////////////////////////////////

void Window::onAutoLoadPath(const QString&)
{
    // file was created
    if (QFile(filename).open(QIODevice::ReadOnly))
    {
        watcher.removePaths(watcher.directories());
        watcher.addPath(filename);
        if (autoreload)
        {
            Q_ASSERT(!filename.isEmpty());
            loadFile(filename, true);
        }
    }
}

////////////////////////////////////////////////////////////////////////////////

bool Window::saveFile(QString f)
{
    QFile file(f);
    if (!QFileInfo(QFileInfo(f).path()).isWritable())
    {

        QMessageBox m(this);
        m.setText(T("Failed to save file"));
        m.setInformativeText(T("<code>%1</code><br>is not writable").arg(f));
        m.addButton(QMessageBox::Ok);
        m.setIcon(QMessageBox::Critical);
        m.setWindowModality(Qt::WindowModal);
        m.exec();
        return false;
    }
    if (!file.open(QIODevice::WriteOnly))
    {
        QMessageBox m(this);
        m.setText(T("Failed to save file"));
        m.setInformativeText(T("<code>%1</code><br>does not exist").arg(f));
        m.addButton(QMessageBox::Ok);
        m.setIcon(QMessageBox::Critical);
        m.setWindowModality(Qt::WindowModal);
        m.exec();
        return false;
    }
    else
    {
        QTextStream out(&file);
        out << editor->getScript();
        out.flush();

        editor->setModified(false);
        // (a preview that is open reads the saved script: the app is bundled again, and its window reads it again by itself)
        if (m_previewProcess && m_previewProcess->state() != QProcess::NotRunning) packApp(m_previewPath, nullptr);
        return true;
    }
}

bool Window::onSave(bool)
{
    // (a file opened from the script in its own tab is saved by its own Save)
    if (editor->saveCurrentAuxiliary())
    {
        return true;
    }
    if (filename.isEmpty() || filename.startsWith(":/"))
    {
        return onSaveAs();
    }
    else
    {
        return saveFile(filename);
    }
}

void Window::onCancelRender(bool)
{
    // (Escape with no mode to leave cancels what is being rendered.  With nothing rendering it leaves the picture alone: it used to take every finished shape out of the viewport as well,
    // while the model tree went on listing them and the status bar said "Rendered in ...")
    if (!view->isRendering()) return;
    view->cancelShapes();
}

void Window::onAutosave()
{
    if (automated || filename.isEmpty() || filename.startsWith(":/") || !isWindowModified())
    {
        return;
    }

    // Deliberately bypasses saveFile(), which pops a blocking error dialog
    // on failure -- that's fine for an explicit Save, but wrong for a
    // silent background timer (e.g. a transient OneDrive lock would pop a
    // dialog every 5 seconds, forever). Fail silently instead; the next
    // tick (or an explicit Save) will catch up.
    QFile file(filename);
    if (file.open(QIODevice::WriteOnly))
    {
        QTextStream out(&file);
        out << editor->getScript();
        editor->setModified(false);
    }
}

bool Window::onSaveAs(bool)
{
    // (the folder saved to last, with the name of this script: a file of another name is never proposed to be written over)
    const bool untitled = filename.isEmpty() || filename.startsWith(":/");
    QString f = QFileDialog::getSaveFileName(this, T("Save as"),
            FileMemory::startNamed("save-as", workingDirectory(), untitled ? QString() : QFileInfo(filename).fileName()),
            T("FielDes scripts (*%1);;Any files (*)").arg(editor->getExtension()));
    if (!f.isEmpty())
    {
        FileMemory::remember("save-as", f);
        if (saveFile(f))
        {
            setFilename(f);
            return true;
        }
    }
    return false;
}

////////////////////////////////////////////////////////////////////////////////

bool Window::onNew(bool)
{
    return reset(Language::LANGUAGE_NONE);
}

void Window::closeEvent(QCloseEvent* event)
{
    if (closing)
    {
        event->accept();
    }
    else
    {
        switch (checkUnsaved())
        {
            case QMessageBox::Save:     onSave();   /* FALLTHROUGH */
            case QMessageBox::Ok:                   /* FALLTHROUGH */
            case QMessageBox::Discard:  event->accept(); break;
            case QMessageBox::Cancel:   event->ignore(); break;
            default:                    assert(false);
        }
        closing = event->isAccepted();
        if (closing)
        {
            PopOut::dockAll(!automated);          // (what is pulled out goes back first: the window's geometry and splitter are saved as one window, and are pulled out again at the next start)
            if (!automated)
            {
                settings.setValue("window-geometry", saveGeometry());
                settings.setValue("window-state", saveState());
                if (auto sp = qobject_cast<QSplitter*>(centralWidget()))
                {
                    settings.setValue("splitter-state", sp->saveState());
                }
            }
            view->cancelShapes();

            // The program ends with its window.  What it is still calculating is told to give up now: the interpreter's thread is waited for
            // when the window is taken down, and a solve of minutes looks at nothing but this flag, so without it the process stayed in the
            // task manager until the solve was over.  And what has not gone a few seconds later is not waited for: everything the user
            // had was saved above, so the process ends
            libfive::run_progress::requestCancel();
            settings.sync();
            std::thread([] {
                std::this_thread::sleep_for(std::chrono::seconds(6));
                std::_Exit(0);
            }).detach();
        }
    }
}

////////////////////////////////////////////////////////////////////////////////

void Window::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls() &&
        event->mimeData()->urls().size())
    {
        const auto f = event->mimeData()->urls().front().fileName().toLower();
        if (f.endsWith(".py") ||
            f.endsWith(".step") || f.endsWith(".stp") || f.endsWith(".stl") ||
            f.endsWith(".obj") || f.endsWith(".ply") || f.endsWith(".3mf") ||
            f.endsWith(".glb") || f.endsWith(".gltf") ||
            f.endsWith(".fbx") || f.endsWith(".off") || f.endsWith(".dxf"))
        {
            event->acceptProposedAction();
        }
    }
}

bool Window::dropEvent_(QDropEvent* event)
{
    const QString local = event->mimeData()->urls().first().toLocalFile();
    const QString ext = QFileInfo(local).suffix().toLower();
    if (ext == "step" || ext == "stp" || ext == "stl" || ext == "obj" ||
        ext == "ply" || ext == "3mf" || ext == "glb" || ext == "gltf" || ext == "fbx" || ext == "off" || ext == "dxf")
    {
        importModel(local);   // models are added to the current script
        return true;
    }
    if (ext == "fieldesapp")
    {
        // An app is not a script to edit: it opens in its own window
        return openFile(local);
    }

    CHECK_UNSAVED();

    QString f = local.isEmpty() ? event->mimeData()->urls().first().path() : local;
    if (!f.isEmpty() && loadFile(f))
    {
        setFilename(f);
        return true;
    }
    return false;
}

void Window::dropEvent(QDropEvent* event)
{
    dropEvent_(event);
}

////////////////////////////////////////////////////////////////////////////////

QMessageBox::StandardButton Window::checkUnsaved()
{
    if (tour && tour->ownsDocument() && (filename.isEmpty() || filename.startsWith(":/"))) return QMessageBox::Ok;
    const QStringList others = editor->modifiedAuxiliary();
    if (!others.isEmpty() && !automated)
    {
        QMessageBox m(this);
        m.setText(T("Do you want to save your changes to %1?").arg(others.join(", ")));
        m.setInformativeText(T("If you don't save, your changes will be lost"));
        m.addButton(QMessageBox::Discard);
        m.addButton(QMessageBox::Cancel);
        m.addButton(QMessageBox::Save);
        m.setIcon(QMessageBox::Warning);
        m.setWindowModality(Qt::WindowModal);
        const int r = m.exec();
        if (r == QMessageBox::Cancel) return QMessageBox::Cancel;
        if (r == QMessageBox::Save && !editor->saveAllAuxiliary()) return QMessageBox::Cancel;
    }
    if (isWindowModified())
    {
        QMessageBox m(this);
        m.setText(T("Do you want to save your changes to this document?"));
        m.setInformativeText(T("If you don't save, your changes will be lost"));
        m.addButton(QMessageBox::Discard);
        m.addButton(QMessageBox::Cancel);
        m.addButton(QMessageBox::Save);
        m.setIcon(QMessageBox::Warning);
        m.setWindowModality(Qt::WindowModal);
        return static_cast<QMessageBox::StandardButton>(m.exec());
    }
    else
    {
        return QMessageBox::Ok;
    }
}

void Window::addRecentFile(const QString& f)
{
    if (f.isEmpty() || f.startsWith(":/") || automated)
    {
        return;
    }
    QStringList r = settings.value("recent-files").toStringList();
    const QString abs = QFileInfo(f).absoluteFilePath();
    r.removeAll(abs);
    r.prepend(abs);
    while (r.size() > 12)
    {
        r.removeLast();
    }
    settings.setValue("recent-files", r);
    updateRecentMenu();
}

void Window::addRecentImport(const QString& f)
{
    if (f.isEmpty() || automated) return;
    QStringList r = settings.value("recent-imports").toStringList();
    const QString abs = QFileInfo(f).absoluteFilePath();
    r.removeAll(abs);
    r.prepend(abs);
    while (r.size() > 12) r.removeLast();
    settings.setValue("recent-imports", r);
}

void Window::showRecent(QWidget* below, bool imports)
{
    // The list of the files opened (scripts) or imported (models) lately, newest first; one that is gone is left out
    auto menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const QString key = imports ? "recent-imports" : "recent-files";
    int n = 0;
    for (const auto& f : settings.value(key).toStringList())
    {
        const QFileInfo fi(f);
        if (!fi.exists()) continue;
        ++n;
        auto a = menu->addAction(fi.fileName() + "    " + QDir::toNativeSeparators(fi.path()));
        a->setToolTip(QDir::toNativeSeparators(fi.absoluteFilePath()));
        connect(a, &QAction::triggered, this, [=]{ if (imports) importModel(f); else openFile(f); });
    }
    if (n == 0)
    {
        menu->addAction(imports ? T("No model has been imported yet") : T("No script has been opened yet"))->setEnabled(false);
    }
    else
    {
        menu->addSeparator();
        connect(menu->addAction(T("Clear list")), &QAction::triggered, this, [=]{
            settings.remove(key);
            updateRecentMenu();
        });
    }
    menu->popup(below->mapToGlobal(QPoint(-30, below->height())));
}

void Window::updateRecentMenu()
{
    if (!recent_menu)
    {
        return;
    }
    recent_menu->clear();
    int n = 0;
    for (const auto& f : settings.value("recent-files").toStringList())
    {
        const QFileInfo fi(f);
        if (!fi.exists())
        {
            continue;
        }
        ++n;
        const QString text = (n <= 9 ? QString("&%1  ").arg(n) : QString("    ")) +
            fi.fileName() + "    " + QDir::toNativeSeparators(fi.path());
        auto a = recent_menu->addAction(text);
        connect(a, &QAction::triggered, this, [=]{ openFile(f); });
    }
    if (n)
    {
        recent_menu->addSeparator();
        connect(recent_menu->addAction(T("Clear list")), &QAction::triggered, this, [this]{
            settings.remove("recent-files");
            updateRecentMenu();
        });
    }
    recent_menu->setEnabled(n > 0);
}

void Window::setFilename(const QString& f)
{
    filename = f;
    fieldesSetCacheOwner(f);          // (the meshes the render cache keeps while this script is open are noted as its: the sweep of the folder goes by that)
    editor->setFilePath(f);
    addRecentFile(f);
    if (filename.startsWith(":/"))
    {
        QString title = T("%1 (read-only)").arg(QFileInfo(filename).fileName());
        #if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
            setWindowTitle(title+"[*]");
        #else
            setWindowTitle(title);
        #endif
    }
    else
    {
        #if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
            setWindowTitle(QFileInfo(filename).fileName() + "[*]");
        #else
            setWindowTitle(QString());
        #endif
        setWindowFilePath(f);
        // Scripts run in their own folder, so the relative paths they use ("step/part.step") work
        if (!filename.isEmpty()) QDir::setCurrent(QFileInfo(filename).absolutePath());
    }

    // Store the target file as our autoreload target
    // (even though we'll only do reloading if the menu option is set)
    auto watched_files = watcher.files();
    if (!watched_files.empty())
    {
        watcher.removePaths(watched_files);
    }
    if (!filename.startsWith(":/") && !filename.isEmpty())
    {
        watcher.addPath(filename);
    }
}

QString Window::workingDirectory() const
{
    return (filename.startsWith(":/") || filename.isEmpty())
        ? QDir::homePath()
        : QFileInfo(filename).dir().absolutePath();
}

////////////////////////////////////////////////////////////////////////////////

QJsonObject Window::packApp(const QString& path, QString* error)
{
    const bool untitled = filename.isEmpty() || filename.startsWith(":/");
    QJsonObject request;
    request["source"] = editor->getScript();
    request["dir"] = untitled ? QDir::currentPath() : QFileInfo(filename).dir().absolutePath();
    request["out"] = path;
    QString why;
    const QString text = editor->callSupport("app_export", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &why);
    const auto report = QJsonDocument::fromJson(text.toUtf8()).object();
    if (report.isEmpty() || report.contains("error"))
    {
        if (error) *error = report["error"].toString().isEmpty() ? why : report["error"].toString();
        return QJsonObject();
    }
    return report;
}

void Window::offerFileAssociation()
{
    QSettings s;
    if (FileAssociation::isRegistered() || s.value("apps/association-asked", false).toBool()) return;
    s.setValue("apps/association-asked", true);
    const auto answer = QMessageBox::question(
        this, T("Open apps with a double click?"),
        T("Open app files?\n\nThen a double click on an app opens it in its form. You can change this at any time in Settings."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes) return;
    QString why;
    if (!FileAssociation::registerForUser(&why))
        QMessageBox::warning(this, "FielDes", T("The file type could not be registered: %1").arg(why));
}

void Window::onExportApp(bool)
{
    const bool untitled = filename.isEmpty() || filename.startsWith(":/");
    const QString base = untitled ? QString("app") : QFileInfo(filename).completeBaseName();
    const QString dir = untitled ? QDir::homePath() : QFileInfo(filename).dir().absolutePath();
    // (the step of the guided tour that sends the script out as an app writes nothing either: see onExport)
    if (property("tourNoWrite").toBool())
    {
        statusBar()->showMessage(T("In the tour nothing is written: the window that asks where to save it does not open."), 6000);
        return;
    }
    QString out = QFileDialog::getSaveFileName(this, T("Export as app"), FileMemory::startNamed("export-app", dir, base + ".fieldesapp"), T("FielDes apps (*.fieldesapp)"));
    if (out.isEmpty()) return;
    FileMemory::remember("export-app", out);
    exportAppTo(out);
}

void Window::exportAppTo(QString out)
{
    if (!out.endsWith(".fieldesapp", Qt::CaseInsensitive)) out += ".fieldesapp";
    QString error;
    const auto report = packApp(out, &error);
    if (report.isEmpty())
    {
        QMessageBox::critical(this, T("Export as app"), T("The app could not be made: %1").arg(error));
        return;
    }
    QStringList details;
    for (const auto p : report["problems"].toArray())
    {
        const auto o = p.toObject();
        details << (o["line"].toInt() > 0 ? T("Problem (line %1): %2").arg(o["line"].toInt()).arg(o["message"].toString()) : T("Problem: %1").arg(o["message"].toString()));
    }
    for (const auto w : report["warnings"].toArray()) details << T("Note: %1").arg(w.toString());
    QStringList names;
    for (const auto i : report["inputs"].toArray()) names << i.toObject()["label"].toString();
    QStringList blockNames;
    for (const auto b : report["blocks"].toArray()) blockNames << b.toString();
    const qint64 size = qint64(report["size"].toDouble());
    const QString sizeText = size < 1024 * 1024 ? QString("%1 KB").arg(qMax<qint64>(1, size / 1024)) : QString("%1 MB").arg(size / 1048576.0, 0, 'f', 1);
    QMessageBox box(this);
    box.setIcon(details.isEmpty() ? QMessageBox::Information : QMessageBox::Warning);
    box.setWindowTitle(T("Export as app"));
    box.setText(T("<b>%1</b> is made.").arg(QFileInfo(out).fileName().toHtmlEscaped()));
    box.setInformativeText(T("Inputs: %1\nCustom blocks: %2\nFiles that come along: %3\nSize: %4")
                               .arg(names.isEmpty() ? T("none") : names.join(", "))
                               .arg(blockNames.isEmpty() ? T("none") : blockNames.join(", "))
                               .arg(report["files"].toArray().size())
                               .arg(sizeText));
    if (!details.isEmpty()) box.setDetailedText(details.join("\n"));
    auto openButton = box.addButton(T("Open the app"), QMessageBox::AcceptRole);
    auto folderButton = box.addButton(T("Show in folder"), QMessageBox::ActionRole);
    box.addButton(T("Close"), QMessageBox::RejectRole);
    // (what is wrong is shown at once: the details are not hidden behind a button)
    if (!details.isEmpty())
        for (auto b : box.findChildren<QPushButton*>())
            if (b->text().contains("Show Details") || b->text().contains("Details")) { b->click(); break; }
    if (automated)
    {
        // (a test run: the window is photographed where a person would read it, and closed)
        const QString shot = qEnvironmentVariable("FIELDES_APP_DIALOG_SHOT");
        QTimer::singleShot(1500, &box, [&box, shot] { if (!shot.isEmpty()) box.grab().save(shot); box.reject(); });
    }
    box.exec();
    if (box.clickedButton() == openButton)
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {out});
    else if (box.clickedButton() == folderButton)
        showFileInFolder(out);
    if (!automated) offerFileAssociation();
}

void Window::onPreviewApp(bool)
{
    const QString folder = QDir(QDir::tempPath()).filePath("FielDes-preview");
    QDir().mkpath(folder);
    const bool untitled = filename.isEmpty() || filename.startsWith(":/");
    QString base = untitled ? QString("untitled") : QFileInfo(filename).completeBaseName();
    base.replace(QRegularExpression("[^\\w.-]+"), "_");
    m_previewPath = QDir(folder).filePath(base + ".fieldesapp");
    QString error;
    const auto report = packApp(m_previewPath, &error);
    if (report.isEmpty())
    {
        QMessageBox::critical(this, T("Preview as app"), T("The app could not be made: %1").arg(error));
        return;
    }
    const auto problems = report["problems"].toArray();
    if (!problems.isEmpty())
    {
        const auto o = problems.first().toObject();
        statusBar()->showMessage(T("The app has a problem (line %1): %2").arg(o["line"].toInt()).arg(o["message"].toString()), 12000);
    }
    if (m_previewProcess && m_previewProcess->state() != QProcess::NotRunning)
    {
        if (problems.isEmpty()) statusBar()->showMessage(T("The app window reads the new version by itself."), 5000);
        return;
    }
    if (!m_previewProcess) m_previewProcess = new QProcess(this);
    m_previewProcess->start(QCoreApplication::applicationFilePath(), {m_previewPath});
}

void Window::onExportReady(QList<const libfive::Mesh*> shapes)
{
    disconnect(view, &View::meshesReady, this, &Window::onExportReady);
    // (the meshes are written as STL; another format is made from that file by the library, which knows them all)
    const QString target = export_filename;
    const bool stl = target.endsWith(".stl", Qt::CaseInsensitive);
    const QString written = stl ? target : QDir::temp().filePath(QString("fieldes_export_%1.stl").arg(QCoreApplication::applicationPid()));
    bool saved = libfive::Mesh::saveSTL(written.toStdString(), std::list<const libfive::Mesh*>(shapes.begin(), shapes.end()));
    QString why;
    if (saved && !stl)
    {
        QJsonObject request{{"source", written}, {"target", target}};
        QString error;
        editor->callSupport("convert_mesh", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
        QFile::remove(written);
        if (!error.isEmpty()) { saved = false; why = error; }
    }
    if (!saved)
    {
        QMessageBox m(this);
        m.setText(T("Could not save file"));
        m.setInformativeText(why.isEmpty() ? T("Check the console for more information") : why);
        m.addButton(QMessageBox::Ok);
        m.setIcon(QMessageBox::Critical);
        m.setWindowModality(Qt::WindowModal);
        m.exec();
    }
    else
    {
        statusBar()->showMessage(T("Exported to %1").arg(QDir::toNativeSeparators(target)), 6000);
    }
    emit(exportDone());
}

void Window::onExport(bool)
{
    static const QString filters = T("STL (*.stl);;OBJ (*.obj);;PLY (*.ply);;3MF (*.3mf);;glTF binary (*.glb);;glTF (*.gltf);;"
                                     "FBX (*.fbx);;OFF (*.off);;DXF (*.dxf)");
    if (property("tourNoWrite").toBool())
    {
        statusBar()->showMessage(T("In the tour nothing is written: the window that asks where to save it does not open."), 6000);
        return;
    }
    // (the window starts on the file written last, in its format)
    QString chosen;
    const QString before = FileMemory::last("export-mesh");
    for (const QString& f : filters.split(";;"))
        if (!before.isEmpty() && f.contains("*." + QFileInfo(before).suffix().toLower() + ")")) chosen = f;
    export_filename = QFileDialog::getSaveFileName(this, T("Export mesh"), FileMemory::start("export-mesh", workingDirectory()), filters, &chosen);
    if (export_filename.isEmpty())
    {
        return;
    }
    static const QStringList known = {".stl", ".obj", ".ply", ".3mf", ".glb", ".gltf", ".fbx", ".off", ".dxf"};
    bool has = false;
    for (const QString& k : known) has = has || export_filename.endsWith(k, Qt::CaseInsensitive);
    if (!has)
    {
        // (no extension typed: the one of the filter chosen, "STL (*.stl)")
        const QRegularExpressionMatch m = QRegularExpression(R"(\*(\.\w+)\))").match(chosen);
        export_filename += m.hasMatch() ? m.captured(1) : QString(".stl");
    }
    FileMemory::remember("export-mesh", export_filename);

    connect(view, &View::meshesReady, this, &Window::onExportReady);

    auto p = new QProgressDialog(this);
    p->setCancelButton(nullptr);
    p->setWindowModality(Qt::WindowModal);
    p->setLabelText(T("Exporting..."));
    p->setMaximum(0);

    // If we cancel the export (by pressing escape), then we shouldn't
    // run the final export step (of actually saving the meshes)
    connect(p, &QProgressDialog::rejected, this, [=](){
            disconnect(view, &View::meshesReady, this, &Window::onExportReady);
            this->export_filename = ""; });

    // Delete the progress dialog when we finish or cancel the export
    connect(this, &Window::exportDone, p, &QProgressDialog::deleteLater);
    connect(p, &QProgressDialog::rejected, p, &QProgressDialog::deleteLater);

    p->show();
    view->checkMeshes();
}

////////////////////////////////////////////////////////////////////////////////

void Window::exportModel(const QString& var, const QString& kind, const QString& ext)
{
    static const QHash<QString, QString> names = {
        {".stl", "STL"}, {".obj", "OBJ"}, {".ply", "PLY"}, {".3mf", "3MF"}, {".glb", "glTF binary"}, {".gltf", "glTF"}, {".fbx", "FBX"},
        {".off", "OFF"}, {".dxf", "DXF"}, {".vti", "VTK image data"}, {".csv", "CSV"}, {".inp", "Abaqus / CalculiX"}, {".bdf", "Nastran"},
        {".msh", "Gmsh"}, {".vtu", "VTK"}, {".unv", "I-DEAS"}, {".txt", "text"}};
    QSettings settings;
    const QString folder = settings.value("export-folder", workingDirectory()).toString();
    const QString filter = T("%1 files (*%2)").arg(names.value(ext, ext.mid(1).toUpper()), ext);
    QString path = QFileDialog::getSaveFileName(this, T("Export %1").arg(var), QDir(folder).filePath(var + ext), filter);
    if (path.isEmpty()) return;
    if (!path.endsWith(ext, Qt::CaseInsensitive)) path += ext;
    settings.setValue("export-folder", QFileInfo(path).absolutePath());
    exportModelTo(var, kind, path);
}

void Window::exportModelTo(const QString& var, const QString& kind, const QString& path)
{
    QJsonObject request{{"kind", kind}, {"var", var}, {"path", path}};
    const QString json = QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact));
    auto progress = new QProgressDialog(T("Exporting %1...").arg(var), QString(), 0, 0, this);
    progress->setCancelButton(nullptr);
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(400);
    auto watcher = new QFutureWatcher<QPair<QString, QString>>(this);
    connect(watcher, &QFutureWatcher<QPair<QString, QString>>::finished, this, [this, progress, watcher, path] {
        const auto done = watcher->result();
        progress->close();
        progress->deleteLater();
        watcher->deleteLater();
        if (!done.second.isEmpty())
        {
            QMessageBox m(this);
            m.setText(T("Could not export"));
            m.setInformativeText(done.second);
            m.addButton(QMessageBox::Ok);
            m.setIcon(QMessageBox::Warning);
            m.setWindowModality(Qt::WindowModal);
            m.exec();
            std::cerr << "export failed: " << done.second.toStdString() << std::endl;
            return;
        }
        const QString text = QJsonDocument::fromJson(done.first.toUtf8()).object()["text"].toString(path);
        statusBar()->showMessage(T("Exported to %1").arg(QDir::toNativeSeparators(text)), 8000);
        std::cerr << "export done: " << text.toStdString() << std::endl;
    });
    // (written by the library on its own thread: the window stays alive, and the script goes on running)
    watcher->setFuture(QtConcurrent::run([this, json]() {
        QString error;
        const QString out = editor->callSupport("export_model", json, &error);
        return qMakePair(out, error);
    }));
}

////////////////////////////////////////////////////////////////////////////////

PrimitivesDialog* Window::openPrimitivesDialog()
{
    if (m_primitivesDialog)
    {
        m_primitivesDialog->raise();
        m_primitivesDialog->activateWindow();
        return m_primitivesDialog;
    }
    PrimitivesDialog::Hooks hooks;
    hooks.manage = [this](const QString& request) { return editor->callSupport("primitives_manage", request, nullptr); };
    hooks.selection = [this]() { return view->scenePanel()->selectedModelFacts(); };
    hooks.source = [this]() { return editor->getScript(); };
    hooks.changed = [this]() { view->reloadMenuCatalog(); };
    m_primitivesDialog = new PrimitivesDialog(hooks, this);
    m_primitivesDialog->show();
    return m_primitivesDialog;
}

void Window::applyTheme()
{
    Theme::apply(*qApp);
    editor->applyTheme();
    if (m_themeDialog && m_themeRefresh) m_themeRefresh();
}

void Window::openSolverDialog()
{
    if (m_solverDialog)
    {
        m_solverDialog->raise();
        m_solverDialog->activateWindow();
        return;
    }
    auto dialog = new QDialog(this);
    dialog->setObjectName("SolverDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(T("Solver"));
    dialog->resize(1000, 640);
    m_solverDialog = dialog;
    const QString folder = editor->callSupport("solvers_folder", QString(), nullptr);
    auto layout = new QVBoxLayout(dialog);
    auto note = new QLabel(T("The analyses FielDes has built in are solved in C++: their equations are shown here.  Your own solvers are Python files in the solvers folder -- a function that is given "
                             "the mesh and gives back fields, run by solve('name', part, ...).  Add a file, write a new one, or make a copy of the solver of the library and change its equations."), dialog);
    note->setWordWrap(true);
    layout->addWidget(note);
    auto split = new QSplitter(Qt::Horizontal, dialog);
    auto list = new QListWidget(split);
    list->setObjectName("SolverList");
    list->setMinimumWidth(250);
    auto right = new QWidget(split);
    auto rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    auto title = new QLabel(right);
    title->setObjectName("SolverTitle");
    title->setWordWrap(true);
    title->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    rightLayout->addWidget(title);
    auto equation = new QPlainTextEdit(right);
    equation->setObjectName("SolverEquation");
    equation->setReadOnly(true);
    equation->setMaximumHeight(170);
    equation->setLineWrapMode(QPlainTextEdit::NoWrap);
    equation->setPlaceholderText(T("The equations"));
    rightLayout->addWidget(equation);
    auto source = new QPlainTextEdit(right);
    source->setObjectName("SolverSource");
    source->setLineWrapMode(QPlainTextEdit::NoWrap);
    source->setPlaceholderText(T("The Python file of the solver"));
    {
        QFont mono("Consolas");
        mono.setStyleHint(QFont::Monospace);
        equation->setFont(mono);
        source->setFont(mono);
    }
    rightLayout->addWidget(source, 1);
    auto status = new QLabel(right);
    status->setObjectName("SolverStatus");
    status->setWordWrap(true);
    rightLayout->addWidget(status);
    split->addWidget(list);
    split->addWidget(right);
    split->setStretchFactor(1, 1);
    layout->addWidget(split, 1);
    auto buttons = new QHBoxLayout;
    auto newButton = new QPushButton(T("New solver..."), dialog);
    auto fileButton = new QPushButton(T("Add from a file..."), dialog);
    auto copyButton = new QPushButton(T("Make an editable copy"), dialog);
    auto saveButton = new QPushButton(T("Save and check"), dialog);
    auto deleteButton = new QPushButton(T("Delete"), dialog);
    auto resetButton = new QPushButton(T("Reset to default"), dialog);
    auto previousButton = new QPushButton(T("Previous version"), dialog);
    auto folderButton = new QPushButton(T("Open the folder"), dialog);
    auto closeButton = new QPushButton(T("Close"), dialog);
    newButton->setObjectName("SolverNew");
    saveButton->setObjectName("SolverSave");
    resetButton->setObjectName("SolverReset");
    previousButton->setObjectName("SolverPrevious");
    resetButton->setToolTip(T("Put back the text this solver started with -- the library's, the template's, or the file as you added it -- in the editor.  Nothing is written until Save and check, and Ctrl+Z brings back what was there"));
    previousButton->setToolTip(T("Put the text this file had before the last save in the editor.  Nothing is written until Save and check"));
    for (auto b : {newButton, fileButton, copyButton, saveButton, resetButton, previousButton, deleteButton, folderButton}) buttons->addWidget(b);
    buttons->addStretch(1);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);
    connect(closeButton, &QPushButton::clicked, dialog, &QDialog::close);

    auto entries = std::make_shared<QJsonArray>();
    auto ask = [this](const QString& function, const QJsonObject& request) {
        QString error;
        const QString out = editor->callSupport(function, QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &error);
        return qMakePair(out, error);
    };
    auto showCurrent = [=] {
        const int row = list->currentRow();
        const QJsonObject e = (row >= 0 && row < entries->size()) ? entries->at(row).toObject() : QJsonObject();
        const QString kind = e["kind"].toString();
        title->setText(e.isEmpty() ? QString() : "<b>" + e["name"].toString().toHtmlEscaped() + "</b> &nbsp; " + e["description"].toString().toHtmlEscaped() +
                       (kind == "builtin" ? " &nbsp; <i>" + T("built in, solved in C++").toHtmlEscaped() + "</i>"
                        : kind == "library" ? " &nbsp; <i>" + T("of the library: make a copy to change it").toHtmlEscaped() + "</i>"
                        : kind == "broken" ? " &nbsp; <i>" + T("did not read").toHtmlEscaped() + "</i>" : QString()));
        equation->setPlainText(e["equation"].toString());
        source->setPlainText(e["source"].toString());
        const bool editable = e["editable"].toBool();
        source->setReadOnly(!editable);
        source->setVisible(kind != "builtin");
        saveButton->setEnabled(editable);
        deleteButton->setEnabled(editable);
        copyButton->setEnabled(kind == "library");
        resetButton->setEnabled(editable && !e["default"].toString().isEmpty());
        previousButton->setEnabled(editable && !e["backup"].toString().isEmpty());
        // (a built-in analysis has no Python file to show: its equations take the room of the pane)
        const bool builtin = kind == "builtin";
        equation->setMaximumHeight(builtin ? QWIDGETSIZE_MAX : 170);
        rightLayout->setStretchFactor(equation, builtin ? 1 : 0);
    };
    auto refresh = [=](const QString& select) {
        QJsonObject request{{"folder", folder}};
        const auto done = ask("solvers_list", request);
        list->blockSignals(true);
        list->clear();
        *entries = QJsonDocument::fromJson(done.first.toUtf8()).array();
        int at = 0;
        for (int k = 0; k < entries->size(); ++k)
        {
            const QJsonObject e = entries->at(k).toObject();
            const QString kind = e["kind"].toString();
            list->addItem(e["name"].toString() + (kind == "builtin" ? "  (C++)" : kind == "library" ? "  (library)" : kind == "broken" ? "  (error)" : "  (yours)"));
            if (e["name"].toString() == select) at = k;
        }
        list->blockSignals(false);
        list->setCurrentRow(entries->isEmpty() ? -1 : at);
        showCurrent();
    };
    connect(list, &QListWidget::currentRowChanged, dialog, [=](int) { status->clear(); showCurrent(); });
    auto write = [=](const QString& file, const QString& text, bool starting = false) {
        QJsonObject request{{"folder", folder}, {"file", file}, {"source", text}};
        if (starting) request["default"] = text;                // (a solver that is new, copied or added: this is the text it can be reset to)
        const auto done = ask("solvers_save", request);
        const QJsonObject r = QJsonDocument::fromJson(done.first.toUtf8()).object();
        if (r["ok"].toBool())
        {
            status->setStyleSheet(QString());
            status->setText(T("Saved and read: %1").arg(r["names"].toVariant().toStringList().join(", ")));
            refresh(r["names"].toArray().isEmpty() ? QString() : r["names"].toArray().at(0).toString());
            return true;
        }
        status->setStyleSheet("color: #dc322f;");
        status->setText(T("Not saved -- %1").arg(r["error"].toString().isEmpty() ? done.second : r["error"].toString()));
        return false;
    };
    connect(newButton, &QPushButton::clicked, dialog, [=] {
        bool ok = false;
        const QString name = QInputDialog::getText(dialog, T("New solver"), T("The name of the solver (letters, digits and _):"), QLineEdit::Normal, "my_solver", &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        const auto template_ = ask("solvers_template", QJsonObject{{"name", name}});
        QString file = name;
        file.replace(QRegularExpression("[^A-Za-z0-9_]"), "_");
        write(file + ".py", template_.first, true);
    });
    connect(fileButton, &QPushButton::clicked, dialog, [=] {
        const QString path = FileMemory::remember("add-solver", QFileDialog::getOpenFileName(dialog, T("Add a solver"), FileMemory::start("add-solver", workingDirectory()), T("Python files (*.py)")));
        if (path.isEmpty()) return;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) { status->setText(T("The file cannot be read.")); return; }
        write(QFileInfo(path).fileName(), QString::fromUtf8(f.readAll()), true);
    });
    connect(copyButton, &QPushButton::clicked, dialog, [=] {
        const int row = list->currentRow();
        if (row < 0 || row >= entries->size()) return;
        const QString from = entries->at(row).toObject()["name"].toString();
        bool ok = false;
        const QString name = QInputDialog::getText(dialog, T("A copy"), T("The name of the copy:"), QLineEdit::Normal, from + "_2", &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        const auto copied = ask("solvers_template", QJsonObject{{"name", name}, {"copy_of", from}});
        QString file = name;
        file.replace(QRegularExpression("[^A-Za-z0-9_]"), "_");
        write(file + ".py", copied.first, true);
    });
    connect(saveButton, &QPushButton::clicked, dialog, [=] {
        const int row = list->currentRow();
        if (row < 0 || row >= entries->size()) return;
        const QJsonObject e = entries->at(row).toObject();
        if (!e["editable"].toBool()) return;
        write(QFileInfo(e["path"].toString()).fileName(), source->toPlainText());
    });
    // The text goes into the editor as an edit of it (Ctrl+Z brings back what was there); the file is written by Save and check only
    auto putInEditor = [=](const QString& text) {
        QTextCursor cursor(source->document());
        cursor.beginEditBlock();
        cursor.select(QTextCursor::Document);
        cursor.insertText(text);
        cursor.endEditBlock();
    };
    connect(resetButton, &QPushButton::clicked, dialog, [=] {
        const int row = list->currentRow();
        if (row < 0 || row >= entries->size()) return;
        const QJsonObject e = entries->at(row).toObject();
        const QString text = e["default"].toString();
        if (!e["editable"].toBool() || text.isEmpty()) return;
        if (source->toPlainText() == text)
        {
            status->setStyleSheet(QString());
            status->setText(T("It is the default already."));
            return;
        }
        if (QMessageBox::question(dialog, T("Reset to default"), T("Put the default of %1 back in the editor?\nWhat is there now is replaced (Ctrl+Z brings it back); the file is changed when you press Save and check.").arg(e["name"].toString())) != QMessageBox::Yes) return;
        putInEditor(text);
        status->setStyleSheet(QString());
        status->setText(T("The default is in the editor.  Save and check keeps it."));
    });
    connect(previousButton, &QPushButton::clicked, dialog, [=] {
        const int row = list->currentRow();
        if (row < 0 || row >= entries->size()) return;
        const QJsonObject e = entries->at(row).toObject();
        const QString text = e["backup"].toString();
        if (!e["editable"].toBool() || text.isEmpty()) return;
        putInEditor(text);
        status->setStyleSheet(QString());
        status->setText(T("The previous version is in the editor.  Save and check keeps it."));
    });
    connect(deleteButton, &QPushButton::clicked, dialog, [=] {
        const int row = list->currentRow();
        if (row < 0 || row >= entries->size()) return;
        const QJsonObject e = entries->at(row).toObject();
        if (!e["editable"].toBool()) return;
        if (QMessageBox::question(dialog, T("Delete the solver"), T("Delete the file of %1?").arg(e["name"].toString())) != QMessageBox::Yes) return;
        ask("solvers_delete", QJsonObject{{"path", e["path"].toString()}});
        refresh(QString());
    });
    connect(folderButton, &QPushButton::clicked, dialog, [=] {
        QDir().mkpath(folder);
        openOutsideProgram(QUrl::fromLocalFile(folder));
    });
    refresh(QString());
    dialog->show();
}

void Window::openValidation()
{
    if (m_validationDialog)
    {
        m_validationDialog->raise();
        m_validationDialog->activateWindow();
        return;
    }
    // The page is docs/validation.md, beside the program (in a build tree, in the docs of the repository)
    const QDir app(QCoreApplication::applicationDirPath());
    QString path;
    for (const QString& candidate : {app.filePath("docs/validation.md"), app.filePath("../docs/validation.md"), app.filePath("../../docs/validation.md")})
        if (QFileInfo::exists(candidate)) { path = candidate; break; }
    QString content;
    if (!path.isEmpty())
    {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) content = QString::fromUtf8(file.readAll());
    }
    auto dialog = new QDialog(this);
    dialog->setObjectName("ValidationDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(T("Validation and accuracy"));
    dialog->resize(1100, 760);
    m_validationDialog = dialog;
    auto layout = new QVBoxLayout(dialog);
    auto split = new QSplitter(Qt::Horizontal, dialog);
    auto sections = new QListWidget(split);
    sections->setObjectName("ValidationSections");
    sections->setMinimumWidth(200);
    sections->setMaximumWidth(340);
    auto text = new QTextBrowser(split);
    text->setObjectName("ValidationText");
    text->setOpenLinks(false);
    if (content.isEmpty())
    {
        text->setPlainText(T("The validation page is not here: %1").arg(app.filePath("docs/validation.md")));
    }
    else
    {
        text->setMarkdown(content);
    }
    split->addWidget(sections);
    split->addWidget(text);
    split->setStretchFactor(1, 1);
    split->setSizes({250, 850});
    layout->addWidget(split, 1);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    layout->addWidget(buttons);

    // The headings of the page: the list on the left, and the links of the page that point at one (#static-analysis)
    struct Heading { QString title; int level; int position; };
    auto headings = std::make_shared<QList<Heading>>();
    for (QTextBlock block = text->document()->begin(); block.isValid(); block = block.next())
    {
        const int level = block.blockFormat().headingLevel();
        if (level < 1 || block.text().trimmed().isEmpty()) continue;
        headings->append({block.text().trimmed(), level, block.position()});
        auto item = new QListWidgetItem(QString(2 * (level - 1), QChar(' ')) + block.text().trimmed(), sections);
        item->setData(Qt::UserRole, headings->size() - 1);
    }
    auto goTo = [=](int index) {
        if (index < 0 || index >= headings->size()) return;
        const QTextBlock block = text->document()->findBlock(headings->at(index).position);
        const QRectF where = text->document()->documentLayout()->blockBoundingRect(block);
        text->verticalScrollBar()->setValue(int(where.top()));
    };
    connect(sections, &QListWidget::itemClicked, dialog, [=](QListWidgetItem* item) { goTo(item->data(Qt::UserRole).toInt()); });
    auto slug = [](const QString& title) {
        QString out;
        for (const QChar ch : title.toLower())
        {
            if (ch.isLetterOrNumber()) out += ch;
            else if (ch == QChar(' ') || ch == QChar('-')) out += QChar('-');
        }
        return out;
    };
    connect(text, &QTextBrowser::anchorClicked, dialog, [=](const QUrl& url) {
        const QString target = url.toString();
        if (target.startsWith('#'))
        {
            for (int k = 0; k < headings->size(); ++k)
                if (slug(headings->at(k).title) == target.mid(1)) { goTo(k); return; }
            return;
        }
        if (url.scheme() == "http" || url.scheme() == "https") openOutsideProgram(url);
        else if (url.scheme().isEmpty() && url.path().endsWith(".py", Qt::CaseInsensitive))
        {
            const QString file = QFileInfo(url.path()).fileName();
            const QDir where(QCoreApplication::applicationDirPath());
            for (const QString& candidate : {where.filePath("validation/" + file), where.filePath("../validation/" + file), where.filePath("../../validation/" + file)})
                if (QFileInfo::exists(candidate)) { openFile(QFileInfo(candidate).absoluteFilePath()); return; }
            statusBar()->showMessage(T("The script %1 is not in the validation folder next to the program.").arg(file), 8000);
        }
    });
    dialog->show();
}

bool Window::applyUnits(const QJsonObject& choice, bool persist)
{
    QString error;
    const QString out = editor->callSupport("units_set", QString::fromUtf8(QJsonDocument(QJsonObject{{"choice", choice}}).toJson(QJsonDocument::Compact)), &error);
    const QJsonObject state = QJsonDocument::fromJson(out.toUtf8()).object();
    if (state.isEmpty())
    {
        statusBar()->showMessage(T("The units could not be set: %1").arg(error), 8000);
        return false;
    }
    m_unitsState = state;
    Units::setTable(state["table"].toObject());
    if (persist && !automated) Units::save(state["choice"].toObject());       // (a scripted test never changes the user's settings)
    emit(unitsChanged());
    return true;
}

void Window::openUnitsDialog()
{
    if (m_unitsDialog)
    {
        m_unitsDialog->raise();
        m_unitsDialog->activateWindow();
        return;
    }
    if (m_unitsState.isEmpty() && !applyUnits(QJsonObject())) return;         // (what can be chosen is for Python to say)
    auto dialog = new QDialog(this);
    dialog->setObjectName("UnitsDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(T("Units"));
    m_unitsDialog = dialog;
    auto layout = new QVBoxLayout(dialog);
    auto note = new QLabel(T("Scripts and solvers always work in millimetres, newtons, megapascals, kilograms and degrees Celsius, so that a script means the same on every machine.  "
                             "The units chosen here are the ones numbers are shown in -- the ruler, the cards and colour bars of results, the work plane, the value under the cursor -- "
                             "and the length unit mesh files are written in (and read in, when the file does not say)."), dialog);
    note->setWordWrap(true);
    note->setMinimumWidth(440);
    layout->addWidget(note);
    auto form = new QFormLayout;
    layout->addLayout(form);
    const QJsonObject options = m_unitsState["options"].toObject();
    const QJsonObject choice = m_unitsState["choice"].toObject();
    const QList<QPair<QString, QString>> rows = {{"length", T("Length")}, {"force", T("Force")}, {"stress", T("Stress and pressure")},
                                                 {"mass", T("Mass")}, {"temperature", T("Temperature")}};
    auto combos = std::make_shared<QList<QComboBox*>>();
    auto keys = std::make_shared<QStringList>();
    for (const auto& row : rows)
    {
        auto combo = new QComboBox(dialog);
        combo->setObjectName("Units_" + row.first);
        for (const QJsonValue& v : options[row.first].toArray())
            combo->addItem(v.toArray().at(1).toString(), v.toArray().at(0).toString());
        combo->setCurrentIndex(std::max(0, combo->findData(choice[row.first].toString())));
        form->addRow(row.second, combo);
        combos->append(combo);
        keys->append(row.first);
    }
    auto apply = [=] {
        QJsonObject chosen;
        for (int k = 0; k < combos->size(); ++k) chosen[keys->at(k)] = combos->at(k)->currentData().toString();
        applyUnits(chosen, true);
    };
    for (QComboBox* combo : *combos)
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), dialog, [=](int) { apply(); });
    auto buttons = new QHBoxLayout;
    auto reset = new QPushButton(T("Millimetres, newtons, megapascals"), dialog);
    reset->setObjectName("UnitsReset");
    reset->setToolTip(T("Back to the units the program works in"));
    auto closeButton = new QPushButton(T("Close"), dialog);
    buttons->addWidget(reset);
    buttons->addStretch(1);
    buttons->addWidget(closeButton);
    layout->addLayout(buttons);
    connect(reset, &QPushButton::clicked, dialog, [=] { for (QComboBox* combo : *combos) combo->setCurrentIndex(0); });
    connect(closeButton, &QPushButton::clicked, dialog, &QDialog::close);
    dialog->show();
}

void Window::openThemeDialog()
{
    if (m_themeDialog)
    {
        m_themeDialog->raise();
        m_themeDialog->activateWindow();
        return;
    }
    auto dialog = new QDialog(this);
    dialog->setObjectName("ThemeDialog");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(T("Theme"));
    auto layout = new QVBoxLayout(dialog);

    auto top = new QHBoxLayout;
    top->addWidget(new QLabel(T("Colours")));
    auto mode = new QComboBox;
    mode->setObjectName("ThemeMode");
    mode->addItem(T("Light"));
    mode->addItem(T("Dark"));
    mode->setCurrentIndex(Theme::dark() ? 1 : 0);
    top->addWidget(mode, 1);
    layout->addLayout(top);

    auto note = new QLabel(T("Light or dark, and each colour by hand: a click on a colour chooses another. What is not chosen is the default of the set. The choice is kept for the next time."));
    note->setWordWrap(true);
    note->setMinimumWidth(360);
    layout->addWidget(note);

    struct Row { QString key; QString label; QPushButton* swatch; QToolButton* reset; };
    auto rows = std::make_shared<QList<Row>>();
    auto grid = new QGridLayout;
    grid->setColumnStretch(0, 1);
    int r = 0;
    for (const auto& role : Theme::roles())
    {
        auto name = new QLabel(role.label);
        auto swatch = new QPushButton;
        swatch->setObjectName("ThemeSwatch_" + role.key);
        swatch->setFixedSize(76, 24);
        swatch->setFocusPolicy(Qt::NoFocus);
        auto reset = new QToolButton;
        reset->setObjectName("ThemeReset_" + role.key);
        reset->setText(T("Default"));
        reset->setToolTip(T("Back to the default colour of the set"));
        grid->addWidget(name, r, 0);
        grid->addWidget(swatch, r, 1);
        grid->addWidget(reset, r, 2);
        rows->append({role.key, role.label, swatch, reset});
        ++r;
    }
    layout->addLayout(grid);

    auto buttons = new QDialogButtonBox;
    auto resetAll = buttons->addButton(T("Reset colours"), QDialogButtonBox::ResetRole);
    resetAll->setToolTip(T("Every colour of the set that is on back to its default"));
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);

    // The swatches show the colours as they are; the one that is chosen by hand has its Default button
    auto refresh = [rows, mode] {
        {
            QSignalBlocker block(mode);                 // (the set that is on, whoever chose it: this dialog, a test, the settings)
            mode->setCurrentIndex(Theme::dark() ? 1 : 0);
        }
        for (const auto& row : *rows)
        {
            const QColor c = Theme::color(row.key);
            row.swatch->setStyleSheet(QString("QPushButton { background: %1; border: 1px solid %2; border-radius: 4px; }"
                                              "QPushButton:hover { border-color: %3; }").arg(c.name(), Theme::field().name(), Theme::accent.name()));
            row.swatch->setToolTip(c.name() + (Theme::isCustom(row.key) ? QString() : "  " + T("(the default)")));
            row.reset->setEnabled(Theme::isCustom(row.key));
        }
    };
    m_themeRefresh = refresh;
    refresh();

    connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int i) {
        Theme::setMode(i == 1 ? Theme::Mode::Dark : Theme::Mode::Light);
        applyTheme();
    });
    for (const auto& row : *rows)
    {
        const QString key = row.key, label = row.label;
        connect(row.swatch, &QPushButton::clicked, this, [this, key, label, dialog] {
            const QColor c = QColorDialog::getColor(Theme::color(key), dialog, T("Colour: %1").arg(label));
            if (!c.isValid()) return;
            Theme::setColor(key, c);
            applyTheme();
        });
        connect(row.reset, &QToolButton::clicked, this, [this, key] {
            Theme::resetColor(key);
            applyTheme();
        });
    }
    connect(resetAll, &QPushButton::clicked, this, [this] {
        Theme::resetColors();
        applyTheme();
    });
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    connect(dialog, &QObject::destroyed, this, [this] { m_themeRefresh = nullptr; });
    m_themeDialog = dialog;
    dialog->show();
}

void Window::onAbout(bool)
{
    QString info = T("<b>FielDes</b> &mdash; field-driven design<br><br>"
                   "Version %1<br>"
                   "Built on the kernel of <a href=\"https://github.com/libfive/libfive\">libfive</a> "
                   "by Matt Keeter<br><br>").arg(QCoreApplication::applicationVersion());
    const QString revision = libfive_git_revision();
    if (revision != "N/A") info += T("Kernel revision: <code>%1</code><br>").arg(revision);
    info += T("Licence: GPL 2 or later (application), MPL 2.0 (kernel and Python library)");
    QMessageBox::about(this, T("About FielDes"), info);
}

// (where "Report a bug" opens an issue: a program made from this one sets its own address in its build)
#ifndef FIELDES_ISSUES_URL
#define FIELDES_ISSUES_URL "https://github.com/Tinomart/FielDes/issues"
#endif

void Window::onReportBug(bool)
{
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(T("Report a bug"));
    box.setText(T("This opens a new issue on GitHub in your browser."));
    box.setInformativeText(T("The form is filled in with the version of FielDes, your system and your graphics driver. Nothing is sent from here: you read the issue and press the button on "
                             "GitHub yourself. Your script is not in it unless you choose the second button, which copies it to the clipboard for you to paste into the issue "
                             "(a script is too long for a link)."));
    QAbstractButton* plain = box.addButton(T("Open the issue form"), QMessageBox::AcceptRole);
    QAbstractButton* withScript = box.addButton(T("Open it and copy my script"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(static_cast<QPushButton*>(plain));
    box.exec();
    if (box.clickedButton() != plain && box.clickedButton() != withScript) return;
    const bool script = box.clickedButton() == withScript;
    if (script) QGuiApplication::clipboard()->setText(editor->getScript());
    // (the issue is written for the author, in English: the form's questions, and what a bug needs to be found -- the version and what the program runs on)
    const QString revision = libfive_git_revision();
    QString body = "**What happened**\n\n\n**What I expected**\n\n\n**How to make it happen**\n";
    body += script ? "(my script is copied: paste it here)\n" : "(a script that shows it is the best help)\n";
    body += QString("\n---\nFielDes %1").arg(QCoreApplication::applicationVersion());
    if (revision != "N/A") body += QString(" (kernel %1)").arg(revision.left(10));
    body += QString("\n%1 (%2)\nQt %3\nGraphics: %4\n").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture(), QString::fromLatin1(qVersion()), view->graphicsInfo());
    const QUrl url = QUrl::fromEncoded(FIELDES_ISSUES_URL "/new?body=" + QUrl::toPercentEncoding(body));
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
    {
        // (a scripted test never opens the user's browser: it says what it would have opened, and what the clipboard got)
        std::cerr << "automation: issue url " << url.toString(QUrl::FullyDecoded).toStdString() << "\nautomation: clipboard has script " << (script ? 1 : 0) << std::endl;
        return;
    }
    if (!openOutsideProgram(url))
    {
        QMessageBox::warning(this, T("Report a bug"), T("The browser could not be opened. The issues are at %1").arg(FIELDES_ISSUES_URL));
        return;
    }
    statusBar()->showMessage(script ? T("Your script is on the clipboard: paste it into the issue.") : T("The issue form is open in your browser."), 10000);
}

void Window::onImportModel(bool)
{
    // (the guided tour's step about importing opens the window in the folder of the example parts: the part it asks for is there)
    const QString tourDir = property("tourImportDir").toString();
    const QString f = QFileDialog::getOpenFileName(
            this, T("Import model"), !tourDir.isEmpty() && QFileInfo(tourDir).isDir() ? tourDir : FileMemory::start("import-model", workingDirectory()),
            T("CAD models (*.step *.stp *.STEP *.STP *.stl *.STL *.obj *.OBJ *.ply *.PLY *.3mf *.3MF *.glb *.GLB *.gltf *.GLTF *.fbx *.FBX *.off *.OFF *.dxf *.DXF);;"
            "STEP (*.step *.stp);;Triangle meshes (*.stl *.obj *.ply *.3mf *.glb *.gltf *.fbx *.off *.dxf);;Any files (*)"));
    if (!f.isEmpty())
    {
        if (tourDir.isEmpty()) FileMemory::remember("import-model", f);
        importModel(f);
    }
}

void Window::importModel(const QString& path)
{
    addRecentImport(path);
    const QFileInfo fi(path);
    const QString ext = fi.suffix().toLower();
    const bool mesh = (ext == "stl" || ext == "obj" || ext == "ply" || ext == "3mf" ||
                      ext == "glb" || ext == "gltf" || ext == "fbx" || ext == "off" || ext == "dxf");
    const QString script = editor->getScript();
    const QStringList lines = script.split('\n');

    // A fresh, valid variable name from the file name
    QString base = fi.completeBaseName().toLower();
    base.replace(QRegularExpression("[^a-z0-9_]+"), "_");
    base.remove(QRegularExpression("^_+|_+$"));
    if (base.isEmpty()) base = "model";
    if (base[0].isDigit()) base = "m_" + base;
    QString name = base;
    for (int n = 2; QRegularExpression("\\b" + name + "\\b").match(script).hasMatch(); ++n)
    {
        name = base + "_" + QString::number(n);
    }

    const QString nativePath = QDir::toNativeSeparators(fi.absoluteFilePath());
    QStringList code;
    code << "" << "# Imported model: " + fi.fileName();
    QString status;
    // (STL / OBJ / PLY / OFF files carry no units: said explicitly, so it is obvious where to change it; 3MF, GLB, glTF, FBX and DXF files state theirs)
    if (mesh && !(ext == "3mf" || ext == "glb" || ext == "gltf" || ext == "fbx" || ext == "dxf"))
        code << QString("%1 = import_model(r\"%2\", file_units=\"mm\")").arg(name, nativePath);
    else
        code << QString("%1 = import_model(r\"%2\")").arg(name, nativePath);
    m_pendingImport = name;   // part display lines follow once evaluated

    QVector<bool> drop(lines.size(), false);
    if (!QRegularExpression(R"(^\s*view\.set_quality\()", QRegularExpression::MultilineOption).match(script).hasMatch() &&
        !QRegularExpression(R"(\bview\.quality\b)").match(script).hasMatch() &&
        !QRegularExpression(R"(^\s*view\.set_quality\()", QRegularExpression::MultilineOption).match(code.join('\n')).hasMatch())
    {
        code << "view.set_quality(8)";
    }

    // The one import a script needs
    QStringList header;
    if (!QRegularExpression(R"(^\s*(from\s+fieldes\s+import|import\s+fieldes)\b)", QRegularExpression::MultilineOption)
            .match(script).hasMatch())
    {
        header << "from fieldes import *";
    }

    // Assemble the new script: header after the last top-level import,
    // settings statements removed, the import code appended
    int after = -1;
    for (int i=0; i < lines.size(); ++i)
    {
        if (lines[i].startsWith("import ") || lines[i].startsWith("from ")) after = i;
    }
    QStringList out;
    if (after < 0) out << header;
    for (int i=0; i < lines.size(); ++i)
    {
        if (!drop[i]) out << lines[i];
        if (i == after) out << header;
    }
    while (!out.isEmpty() && out.last().trimmed().isEmpty()) out.removeLast();
    out << code;
    out << "";

    QList<TextEdit> edits;
    const int last = lines.size() - 1;
    edits << TextEdit{0, 0, last, int(lines[last].size()), out.join('\n')};
    editor->applyEdits(edits, "Import " + fi.fileName());
    view->zoomOnNextSettings();
    if (auto* panel = view->scenePanel()) panel->frameWhenFitted();
    statusBar()->showMessage(status.isEmpty() ? T("Imported %1").arg(fi.fileName()) : status, 12000);
}

void Window::watchImports(const QString& sceneJson)
{
    QStringList paths;
    const auto doc = QJsonDocument::fromJson(sceneJson.toUtf8()).object();
    for (const auto v : doc["items"].toArray())
    {
        const auto it = v.toObject();
        if (it["kind"].toString() != "import" || !it.contains("path")) continue;
        const QString path = QDir::cleanPath(it["path"].toString());
        if (QFileInfo::exists(path) && !paths.contains(path)) paths << path;
    }
    const QStringList had = m_stepWatcher.files();
    for (const auto& p : had) if (!paths.contains(p)) m_stepWatcher.removePath(p);
    for (const auto& p : paths) if (!had.contains(p)) m_stepWatcher.addPath(p);
}

void Window::saveAsCustomBlock(bool quiet)
{
    QString why;
    const QString script = editor->getScript();
    QString name;
    if (!quiet)
    {
        const QJsonObject ask{{"source", script}, {"suggest", true}};
        const QJsonObject suggested = QJsonDocument::fromJson(editor->callSupport("block_save", QString::fromUtf8(QJsonDocument(ask).toJson(QJsonDocument::Compact)), &why).toUtf8()).object();
        if (suggested.contains("error"))
        {
            QMessageBox::warning(this, T("Save as block"), suggested["error"].toString());
            return;
        }
        bool ok = false;
        name = QInputDialog::getText(this, T("Save as block"),
                                     T("The name of the block: the name of its file in the blocks folder, and of the function that makes the model"),
                                     QLineEdit::Normal, suggested["name"].toString(), &ok).trimmed();
        if (!ok) return;
    }
    const QJsonObject request{{"source", script}, {"name", name}};
    const QString answer = editor->callSupport("block_save", QString::fromUtf8(QJsonDocument(request).toJson(QJsonDocument::Compact)), &why);
    const QJsonObject r = QJsonDocument::fromJson(answer.toUtf8()).object();
    if (r.contains("path"))
    {
        setProperty("lastBlockName", r["name"].toString());          // (the guided tour shows the name that was saved under)
        if (!quiet) statusBar()->showMessage(T("Saved as the custom block %1: %2").arg(r["name"].toString(), QDir::toNativeSeparators(r["path"].toString())), 12000);
        watchBlocks();
        view->reloadMenuCatalog();          // (the menus are read once: the block is in them from now on, without waiting for the folder's watcher)
    }
    else if (!quiet)
        QMessageBox::warning(this, T("Save as block"), r.contains("error") ? r["error"].toString()
                                                                             : (why.isEmpty() ? T("The script could not be saved as a block.") : why));
}

void Window::watchBlocks()
{
    // The interpreter says which folder holds the blocks and which files are in it: the folder and the files are watched
    const QStringList lines = editor->callSupport("blocks_files", QString(), nullptr).split('\n', Qt::SkipEmptyParts);
    if (lines.isEmpty()) return;
    m_blocksFolder = lines.first();
    const QStringList want = lines;
    const QStringList had = m_blocksWatcher.files() + m_blocksWatcher.directories();
    for (const auto& p : had) if (!want.contains(p)) m_blocksWatcher.removePath(p);
    for (const auto& p : want) if (!had.contains(p) && QFileInfo::exists(p)) m_blocksWatcher.addPath(p);
}

void Window::setBlocksFolder(const QString& path)
{
    // (empty: the folder next to FielDes again)
    settings.setValue("blocks-folder", path);
    if (path.isEmpty()) qunsetenv("FIELDES_BLOCKS");
    else qputenv("FIELDES_BLOCKS", path.toLocal8Bit());
    editor->callSupport("set_blocks_folder", path, nullptr);
    watchBlocks();
    editor->onTextChangedDebounce();
}

void Window::onSceneChanged(QString json)
{
    m_lastScene = json;
    watchImports(json);
    watchBlocks();
    if (m_pendingImport.isEmpty())
    {
        return;
    }
    const auto doc = QJsonDocument::fromJson(json.toUtf8()).object();
    // (what an import found is known once its run has ended: the tree read from the text before that has no parts to show)
    if (!doc["run_done"].toBool()) return;
    const QString pending = m_pendingImport;
    m_pendingImport.clear();

    for (const auto v : doc["items"].toArray())
    {
        const auto it = v.toObject();
        if (it["kind"].toString() != "import" || it["list_var"].toString() != pending)
        {
            continue;
        }
        QStringList code;
        int failed = 0;
        for (const auto pv : it["parts"].toArray())
        {
            const auto p = pv.toObject();
            if (!p["ok"].toBool()) { failed++; continue; }
            if (p.contains("var")) continue;
            // Every part of the file: there is no limit on how many are shown
            const int k = p["index"].toInt();
            code << QString("%1_%2 = %1[%2][0]").arg(pending).arg(k) << QString("%1_%2").arg(pending).arg(k);
        }
        if (failed)
        {
            code << QString("# %1 part(s) of this file could not be rebuilt; "
                            "the model tree shows why").arg(failed);
        }
        if (code.isEmpty()) return;
        const int L = it["end_line"].toInt() - 1;
        const QString t = editor->getScript().split('\n').value(L);
        editor->applyEdits({TextEdit{L, int(t.size()), L, int(t.size()), "\n" + code.join('\n')}},
                           "Show imported parts");
        return;
    }
}

// The model the guided tour works on: a new script, not a file (so that nothing of it is saved by accident)
bool Window::loadTourModel()
{
    CHECK_UNSAVED();

    QFile file(":/examples/tour.py");
    if (!file.open(QIODevice::ReadOnly)) return false;
    // (the tour is about the model tree: it is shown whatever it was before)
    for (QAction* a : menuBar()->findChildren<QAction*>())
    {
        if (a->isCheckable() && a->text() == T("Model tree")) a->setChecked(true);
    }
    setFilename("");
    setWindowTitle("FielDes[*]");
    editor->setScript(file.readAll(), false);
    editor->setModified(false);
    editor->guessLanguage("py");
    return true;
}

bool Window::onLoadDefault(bool)
{
    CHECK_UNSAVED();

    editor->loadDefaultScript();
    return true;
}

void Window::onQuit(bool)
{
    Window::close();
}

bool Window::reset(Language::Type t) {
    CHECK_UNSAVED();

    setFilename("");
    setWindowTitle("FielDes[*]");

    if (t != Language::LANGUAGE_NONE) {
        editor->setLanguage(t);
    }
    editor->loadDefaultScript();
    emit(setAutoload(false));
    return true;
}

bool Window::setLanguage(Language::Type t) {
    return reset(t);
}

void Window::onLanguageChanged() {
}

}   // namespace FielDes
