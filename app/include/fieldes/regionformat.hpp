/*
FielDes: field-driven design

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/
#pragma once

#include <QString>
#include <algorithm>
#include <cmath>

namespace FielDes {

/*  A corner of the render region as it is shown and written: a whole number, and for what is smaller than 1 two figures of its own
 *  size (with two fixed decimals the region of a part 2 mm across, which is 0.002 of the unit, was written as nothing at all).
 *  `outward` rounds a value the way the region has to keep covering what it covered: down for a minimum (-1), up for a maximum (+1);
 *  0 is the nearest.  */
inline QString regionNumber(double v, int outward = 0)
{
    if (!std::isfinite(v)) return QStringLiteral("0");
    const double a = std::fabs(v);
    if (a < 1e-9) return QStringLiteral("0");
    const int decimals = a >= 1.0 - 1e-9 ? 0 : std::min(12, 1 - int(std::floor(std::log10(a))));
    const double step = std::pow(10.0, -decimals);
    const double n = outward < 0 ? std::floor(v / step + 1e-6) : outward > 0 ? std::ceil(v / step - 1e-6) : std::round(v / step);
    QString s = QString::number(n * step, 'f', decimals);
    if (decimals > 0)
    {
        while (s.endsWith('0')) s.chop(1);
        if (s.endsWith('.')) s.chop(1);
    }
    return (s == "-0" || s.isEmpty()) ? QStringLiteral("0") : s;
}

}   // namespace FielDes
