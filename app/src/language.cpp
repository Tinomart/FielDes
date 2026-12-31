/*
FielDes: field-driven design
Derived from Studio, a simple GUI for the libfive CAD kernel
Copyright (C) 2021  Matt Keeter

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
#include <functional>
#include <QMetaObject>
#include <QRunnable>
#include "fieldes/language.hpp"
#include "libfive/run_progress.hpp"

namespace FielDes {

namespace {
class DecisionTask : public QRunnable
{
public:
    explicit DecisionTask(std::function<void()> f) : m_f(std::move(f)) {}
    void run() override { m_f(); }
private:
    std::function<void()> m_f;
};
}

Language::Language(Interpreter* interpreter,
                   Formatter* formatter,
                   Syntax* syntax, Type type)
    : m_interpreter(interpreter), m_formatter(formatter), m_syntax(syntax),
      m_type(type), m_showDocsWhenReady(false)
{
    m_decisions.setMaxThreadCount(1);
    // Run halt() in the main thread when the script changes, then pass data
    // into the interpreter worker thread
    connect(this, &Language::onScriptChanged,
            this, [=](QString text){
                m_interpreter->noteRequest();
                Interpreter* interpreter = m_interpreter.data();
                m_decisions.start(new DecisionTask([this, interpreter, text] {
                    QString error;
                    const QString effect = interpreter->callSupport("edit_in_place", text, &error);
                    QMetaObject::invokeMethod(this, [this, text, effect] {
                        if (effect == "inplace")
                        {
                            // (the runs that edits before this one asked for, and that wait, are of an older text now: see Interpreter::absorbed)
                            m_interpreter->setRunScript(text);
                            m_interpreter->absorbed();
                            return;
                        }
                        if (effect == "reaches")
                            libfive::run_progress::requestCancel();
                        if (effect != "defer")
                            m_interpreter->halt();
                        emit(evalRequested(text));
                    }, Qt::QueuedConnection);
                }));
            });
    connect(this, &Language::evalRequested,
            m_interpreter.data(), &Interpreter::eval);

    connect(this, &Language::onResume,
            m_interpreter.data(), &Interpreter::resume);

    // Signals coming out of the interpreter are attached below:
    connect(m_interpreter.data(), &Interpreter::ready,
            this, &Language::onInterpreterReady);
    connect(m_interpreter.data(), &Interpreter::done,
            this, &Language::interpreterDone);
    connect(m_interpreter.data(), &Interpreter::busy,
            this, &Language::interpreterBusy);
    connect(m_interpreter.data(), &Interpreter::partialScene,
            this, &Language::interpreterPartialScene);
    connect(m_interpreter.data(), &Interpreter::partialResult,
            this, &Language::interpreterPartialResult);

    connect(this, &Language::onCursorMoved,
            m_syntax.data(), &Syntax::onCursorMoved);

    // Kick off the interpreter thread, which causes init() to run
    connect(&m_interpreterThread, &QThread::started,
            m_interpreter.data(), &Interpreter::init);
    m_interpreter->preinit();
    m_interpreter->moveToThread(&m_interpreterThread);
    m_interpreterThread.start();
}

Language::~Language() {
    // (a solver that is going is told first: halt() reaches the script only when the call it is in comes back)
    libfive::run_progress::requestCancel();
    m_interpreter->halt();
    m_decisions.clear();                // (the questions that wait for Python are of a script that is going away)
    m_decisions.waitForDone(3000);
    m_interpreterThread.quit();
    m_interpreterThread.wait();
}

void Language::onShowDocs() {
    if (m_docs) {
        m_docs->show();
    } else {
        m_showDocsWhenReady = true;
    }
}

QString Language::defaultScript() {
    return m_interpreter->defaultScript();
}

QString Language::extension() {
    return m_interpreter->extension();
}

Language::Type Language::type() {
    return m_type;
}

void Language::onInterpreterReady(QStringList keywords, Documentation docs) {
    m_syntax->setKeywords(keywords);
    emit(syntaxReady());
    emit(languageReady(keywords, docs));

    m_docs.reset(new DocumentationPane(docs));
    if (m_showDocsWhenReady) {
        m_docs->show();
    }
}

}   // namespace FielDes
