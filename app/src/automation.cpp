/*
FielDes: field-driven design
Derived from Studio, a simple GUI for the libfive CAD kernel

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/
#include <cstdlib>
#include <iostream>

#include <QAbstractButton>
#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QTextStream>
#include <QTimer>
#include <QWidget>

#include "fieldes/automation.hpp"
#include "fieldes/shortcuts.hpp"

namespace FielDes {

Automation::Automation(QWidget* window, QObject* parent)
    : QObject(parent), m_window(window)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &Automation::step);

    add("wait", [this](const QString& a){ m_timer.start(a.toInt()); });
    add("waitfile", [this](const QString& a){
        QString path = a.trimmed();
        int cap = 120;
        const int space = path.lastIndexOf(' ');
        if (space > 0)
        {
            bool numeric = false;
            const int n = path.mid(space + 1).toInt(&numeric);
            if (numeric)
            {
                cap = n;
                path = path.left(space).trimmed();
            }
        }
        m_waitPath = path;
        m_waitUntil = QDateTime::currentMSecsSinceEpoch() + qint64(cap) * 1000;
        m_timer.start(0);
    });
    add("action", [](const QString& id){
        for (auto& e : Shortcuts::entries())
        {
            if (e.id == id && e.action)
            {
                e.action->trigger();
                return;
            }
        }
        std::cerr << "automation: unknown action " << id.toStdString() << "\n";
    });
    add("key", [this](const QString& a){
        const QKeySequence seq(a, QKeySequence::PortableText);
        if (seq.isEmpty()) return;
#if QT_VERSION >= 0x060000
        const auto combo = seq[0];
        const int key = combo.key();
        const auto mods = combo.keyboardModifiers();
#else
        const int combo = seq[0];
        const int key = combo & ~Qt::KeyboardModifierMask;
        const auto mods = Qt::KeyboardModifiers(combo & Qt::KeyboardModifierMask);
#endif
        QString text;
        if (key >= 0x20 && key < 0x7f && !(mods & (Qt::ControlModifier | Qt::AltModifier)))
        {
            text = QChar(key);
            if (!(mods & Qt::ShiftModifier)) text = text.toLower();
        }
        if (key == Qt::Key_Return) text = "\r";
        if (key == Qt::Key_Tab) text = "\t";
        // (a popup, such as the completion list, has the keys while it is open)
        QWidget* w = QApplication::activePopupWidget();
        if (!w) w = QApplication::focusWidget();
        // (a window that is not the active one has no keyboard focus; the widget that would have it is the one that is sent the keys)
        if (!w) w = m_window->focusWidget();
        if (!w) return;
        QKeyEvent press(QEvent::KeyPress, key, mods, text);
        QApplication::sendEvent(w, &press);
        QKeyEvent release(QEvent::KeyRelease, key, mods, text);
        QApplication::sendEvent(w, &release);
    });
    add("type", [this](const QString& a){
        for (QChar c : a)
        {
            QWidget* w = QApplication::focusWidget();
            if (!w) w = m_window->focusWidget();
            if (!w) return;
            const int key = c.toUpper().unicode();
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, QString(c));
            QApplication::sendEvent(w, &press);
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, QString(c));
            QApplication::sendEvent(w, &release);
            QApplication::processEvents();
        }
    });
    // enter: the Return key is pressed in the widget that has the keyboard (the `key` of the window is for the shortcuts of its actions; a box that is typed in takes its number with Return)
    add("enter", [this](const QString&){
        QWidget* w = QApplication::activePopupWidget();
        if (!w) w = QApplication::focusWidget();
        if (!w) w = m_window->focusWidget();
        if (!w) return;
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, "\r");
        QApplication::sendEvent(w, &press);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier, "\r");
        QApplication::sendEvent(w, &release);
        QApplication::processEvents();
    });
    add("grab", [this](const QString& path){
        m_window->grab().save(path);
    });
    add("boxpress", [this](const QString& args){
        const QString picture = args.section(' ', 0, 0);
        const QStringList texts = args.section(' ', 1).trimmed().split('|', Qt::SkipEmptyParts);
        QTimer::singleShot(1500, this, [=](){
            QWidget* box = QApplication::activeModalWidget();
            if (!box) { std::cerr << "automation: boxpress: no window is open" << std::endl; return; }
            for (int i = 0; i < texts.size(); ++i)
            {
                QAbstractButton* found = nullptr;
                for (QAbstractButton* b : box->findChildren<QAbstractButton*>())
                    if (b->text().remove('&') == texts[i]) found = b;
                if (i == texts.size() - 1) box->grab().save(picture);
                std::cerr << "automation: boxpress " << texts[i].toStdString() << (!found ? ": not there" : found->isEnabled() ? ": clicked" : ": greyed out") << std::endl;
                if (found) found->click();
            }
        });
    });
    add("filedialog", [this](const QString& args){
        const QString picture = args.section(' ', 0, 0), what = args.section(' ', 1, 1), path = args.section(' ', 2).trimmed();
        QTimer::singleShot(1500, this, [=](){
            auto* box = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!box) { std::cerr << "automation: filedialog: no file window is open" << std::endl; return; }
            std::cerr << "automation: filedialog folder " << box->directory().absolutePath().toStdString() << " | name " << box->selectedFiles().value(0).toStdString()
                      << " | filter " << box->selectedNameFilter().toStdString() << " | pictured " << (box->grab().save(picture) ? "yes" : "no") << std::endl;
            if (what == "accept")
            {
                if (!path.isEmpty())
                {
                    box->selectFile(path);
                    // (Qt leaves the name box as it is while it has the keyboard: the name is put there as a hand types it)
                    if (auto* name = box->findChild<QLineEdit*>("fileNameEdit")) name->setText(QFileInfo(path).fileName());
                }
                static_cast<QDialog*>(box)->accept();
                if (box->isVisible())
                {
                    std::cerr << "automation: filedialog: it stayed open at accept, closed" << std::endl;
                    box->reject();
                }
            }
            else box->reject();
        });
    });
    add("quit", [this](const QString&){
        m_window->setWindowModified(false);
        QApplication::exit(0);
    });
    add("log", [](const QString& a){ std::cerr << "automation: " << a.toStdString() << "\n"; });
}

bool Automation::load(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
    {
        return false;
    }
    QTextStream in(&f);
    in.setCodec("UTF-8");           // (a script may name a menu or a row in any language)
    while (!in.atEnd())
    {
        const QString line = in.readLine().trimmed();
        if (!line.isEmpty() && !line.startsWith('#'))
        {
            m_lines << line;
        }
    }
    return true;
}

void Automation::start()
{
    m_timer.start(0);
}

void Automation::step()
{
    if (!m_waitPath.isEmpty())
    {
        // (a waitfile is on: the file is there when it exists, is not empty and has not been written for 400 ms)
        const QFileInfo info(m_waitPath);
        const bool there = info.exists() && info.size() > 0 && info.lastModified().msecsTo(QDateTime::currentDateTime()) > 400;
        if (!there && QDateTime::currentMSecsSinceEpoch() < m_waitUntil)
        {
            m_timer.start(200);
            return;
        }
        std::cerr << "automation: " << (there ? "file there: " : "no file after the cap: ") << m_waitPath.toStdString() << "\n";
        m_waitPath.clear();
    }
    while (m_next < m_lines.size())
    {
        const QString line = m_lines[m_next++];
        const QString cmd = line.section(' ', 0, 0);
        const QString args = line.section(' ', 1);
        if (std::getenv("FIELDES_TIMING")) std::cerr << "[at " << QDateTime::currentMSecsSinceEpoch() % 100000000 << " ms] ";
        std::cerr << "automation> " << line.toStdString() << "\n";
        // later <ms> <command>: the command is run that many milliseconds from now, from whatever event loop runs then -- also the loop of a dialog that holds the window, which the script's next line cannot reach
        if (cmd == "later")
        {
            const QString rest = args.section(' ', 1);
            const auto run = m_handlers.find(rest.section(' ', 0, 0));
            if (run == m_handlers.end()) std::cerr << "automation: later: unknown command " << rest.toStdString() << "\n";
            else
            {
                const auto handler = run.value();
                const QString given = rest.section(' ', 1);
                QTimer::singleShot(args.section(' ', 0, 0).toInt(), &m_timer, [handler, given]{ handler(given); });
            }
            continue;
        }
        auto h = m_handlers.find(cmd);
        if (h == m_handlers.end())
        {
            std::cerr << "automation: unknown command " << cmd.toStdString() << "\n";
            continue;
        }
        // (FIELDES_TIMING: how long a command held the window -- a press or a move of the mouse that is slow to be answered is slow here)
        static const bool timing = std::getenv("FIELDES_TIMING") != nullptr;
        QElapsedTimer clock;
        if (timing) clock.start();
        h.value()(args);
        const qint64 handled = timing ? clock.nsecsElapsed() : 0;
        QApplication::processEvents();
        if (timing && cmd != "wait")
            std::cerr << "automation:   " << cmd.toStdString() << " held the window " << double(handled) / 1e6 << " ms, " << double(clock.nsecsElapsed()) / 1e6 << " ms with the events it left\n";
        if (cmd == "wait" || cmd == "waitfile")
        {
            return;   // the timer resumes us
        }
    }
}

}   // namespace FielDes
