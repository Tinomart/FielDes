#pragma once

#include <QSettings>
#include <QString>
#include <QtGlobal>

inline QString modellingSuite()
{
    QString value = qEnvironmentVariable("FIELDES_MODELLING_SUITE");
    if (value.isEmpty())
    {
        QSettings settings(QSettings::defaultFormat(), QSettings::UserScope, "FielDes", "FielDes");
        value = settings.value("modelling/suite", "both").toString();
    }
    return (value == "smooth" || value == "low poly") ? value : QString("both");
}
