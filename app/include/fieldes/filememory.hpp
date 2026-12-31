/*
FielDes: a field-driven modeller on the libfive kernel

This Source Code Form is subject to the terms of the Mozilla Public
License, v. 2.0. If a copy of the MPL was not distributed with this file,
You can obtain one at http://mozilla.org/MPL/2.0/.
*/
#pragma once

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QString>

namespace FileMemory
{
    inline QString last(const char* action)
    {
        const QString path = QSettings().value(QString("file-memory/") + action).toString();
        // (a folder that is gone is no place to start)
        return !path.isEmpty() && QFileInfo(path).absoluteDir().exists() ? path : QString();
    }

    // The file chosen last for `action`, else `otherwise`
    inline QString start(const char* action, const QString& otherwise)
    {
        const QString path = last(action);
        return path.isEmpty() ? otherwise : path;
    }

    // For a window that proposes a name of its own: `name` in the folder chosen last for `action`, else in `folder`
    inline QString startNamed(const char* action, const QString& folder, const QString& name)
    {
        const QString path = last(action);
        return QDir(path.isEmpty() ? folder : QFileInfo(path).absolutePath()).filePath(name);
    }

    // What was chosen is kept; an empty answer (the window was closed) changes nothing.  Gives the answer back
    inline QString remember(const char* action, const QString& chosen)
    {
        if (!chosen.isEmpty()) QSettings().setValue(QString("file-memory/") + action, chosen);
        return chosen;
    }
}
