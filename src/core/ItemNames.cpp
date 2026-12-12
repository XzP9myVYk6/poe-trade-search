// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ItemNames.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace pts {

bool ItemNames::load(const QString& ndjsonPath)
{
    *this = ItemNames();
    QFile f(ndjsonPath);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty())
            continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        const QString ko = o.value(QStringLiteral("name")).toString();
        const QString en = o.value(QStringLiteral("refName")).toString();
        if (ko.isEmpty() || en.isEmpty())
            continue;
        const QString ns = o.value(QStringLiteral("namespace")).toString();
        // 변형판(룬숙련 베이스 등)은 같은 이름이 여러 줄 -> 처음 것만
        if (ns == QStringLiteral("UNIQUE")) {
            m_uniqueKoEn.insert(ko, m_uniqueKoEn.value(ko, en));
            m_uniqueEnKo.insert(en, m_uniqueEnKo.value(en, ko));
        } else if (ns == QStringLiteral("ITEM") || ns == QStringLiteral("GEM")) {
            m_typeKoEn.insert(ko, m_typeKoEn.value(ko, en));
            m_typeEnKo.insert(en, m_typeEnKo.value(en, ko));
        }
    }
    m_loaded = !m_typeKoEn.isEmpty();
    return m_loaded;
}

QString ItemNames::type(const QString& text, bool toEnglish) const
{
    return (toEnglish ? m_typeKoEn : m_typeEnKo).value(text);
}

QString ItemNames::unique(const QString& name, bool toEnglish) const
{
    return (toEnglish ? m_uniqueKoEn : m_uniqueEnKo).value(name);
}

} // namespace pts
