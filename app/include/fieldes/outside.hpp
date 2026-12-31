#pragma once
/*  Everything this program opens OUTSIDE its own windows (a web page, a folder,
 *  a file in the program Windows picks for it) goes through here.  A scripted
 *  test run (FIELDES_AUTOMATION) opens nothing: it says on the error stream what
 *  it would have opened.  */
#include <iostream>

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QUrl>

inline bool openOutsideProgram(const QUrl& url)
{
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
    {
        std::cerr << "automation: would open " << url.toString(QUrl::FullyDecoded).toStdString() << std::endl;
        return true;
    }
    return QDesktopServices::openUrl(url);
}

/*  The folder of a file, with the file selected where the system can do that. */
inline void showFileInFolder(const QString& path)
{
#ifdef Q_OS_WIN
    if (qEnvironmentVariableIsSet("FIELDES_AUTOMATION"))
    {
        std::cerr << "automation: would show in its folder " << path.toStdString() << std::endl;
        return;
    }
    QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(path)});
#else
    openOutsideProgram(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}

/*  For a label or text view that opens its links by itself. */
inline bool linksOpenOutside() { return !qEnvironmentVariableIsSet("FIELDES_AUTOMATION"); }
