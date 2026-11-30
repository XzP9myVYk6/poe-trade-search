// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/UniqueArt.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace pts {

namespace {

QString artKey(const QString& name, const QString& base)
{
    return name + QLatin1Char('\n') + base;
}

} // namespace

bool UniqueArtDb::load(const QString& ndjsonPath)
{
    *this = UniqueArtDb();
    QFile f(ndjsonPath);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        const QString ns = o.value(QStringLiteral("namespace")).toString();
        const QString ref = o.value(QStringLiteral("refName")).toString();
        if (ref.isEmpty())
            continue;
        if (ns == QStringLiteral("ITEM")) {
            // 칸 수는 1이면 생략됨
            m_cells.insert(ref, QPoint(o.value(QStringLiteral("w")).toInt(1), o.value(QStringLiteral("h")).toInt(1)));
        } else if (ns == QStringLiteral("UNIQUE")) {
            const QString base = o.value(QStringLiteral("unique")).toObject().value(QStringLiteral("base")).toString();
            const QString url = o.value(QStringLiteral("icon")).toString();
            // EE2 는 그림을 못 찾은 고유에 "%NOT_FOUND%" 를 넣음
            if (base.isEmpty() || url.isEmpty() || !url.startsWith(QStringLiteral("http")))
                continue;
            const QString key = artKey(ref, base);
            if (!m_icons.contains(key)) // 변형판은 첫 그림만
                m_icons.insert(key, url);
        }
    }
    m_loaded = !m_icons.isEmpty();
    return m_loaded;
}

QString UniqueArtDb::icon(const QString& name, const QString& base) const
{
    return m_icons.value(artKey(name, base));
}

} // namespace pts
