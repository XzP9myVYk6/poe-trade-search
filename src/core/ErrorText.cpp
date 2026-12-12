// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/ErrorText.h"

#include <QRegularExpression>

namespace pts {

QString briefError(const QString& raw)
{
    const QString s = raw.simplified();
    if (s.contains(QStringLiteral("응답하지 않습니다")))
        return s.contains(QStringLiteral("카카오")) ? QStringLiteral("카카오 거래소 응답 없음") : QStringLiteral("거래소 응답 없음");
    if (s.contains(QStringLiteral("요청 제한")))
        return QStringLiteral("요청 제한 (잠시 후 다시)");

    // TradeClient::httpErrorText: "HTTP 502: ..." / "HTTP 403"
    static const QRegularExpression http(QStringLiteral("^HTTP (\\d{3})\\b"));
    if (const auto m = http.match(s); m.hasMatch()) {
        const int code = m.captured(1).toInt();
        return code >= 500 ? QStringLiteral("서버 오류 (HTTP %1)").arg(code) : QStringLiteral("요청 거절 (HTTP %1)").arg(code);
    }
    // 예전 Qt 문구: "Error transferring <url> - server replied: <사유>" (HTTP/2 는 사유가 비어 있음)
    static const QRegularExpression replied(QStringLiteral("server replied:\\s*(.*)$"));
    if (const auto m = replied.match(s); m.hasMatch()) {
        const QString reason = m.captured(1).trimmed();
        return reason.isEmpty() ? QStringLiteral("서버 오류") : QStringLiteral("서버 오류 (%1)").arg(reason.left(30));
    }
    if (s.contains(QStringLiteral("Operation canceled"), Qt::CaseInsensitive) ||
        s.contains(QStringLiteral("timed out"), Qt::CaseInsensitive) || s.contains(QStringLiteral("timeout"), Qt::CaseInsensitive))
        return QStringLiteral("응답 시간 초과");
    if ((s.contains(QStringLiteral("Host"), Qt::CaseInsensitive) && s.contains(QStringLiteral("not found"), Qt::CaseInsensitive)) ||
        s.contains(QStringLiteral("Connection refused"), Qt::CaseInsensitive) ||
        s.contains(QStringLiteral("Network unreachable"), Qt::CaseInsensitive) ||
        s.contains(QStringLiteral("Connection closed"), Qt::CaseInsensitive) ||
        s.contains(QStringLiteral("SSL"), Qt::CaseInsensitive) || s.contains(QStringLiteral("Network access is disabled"), Qt::CaseInsensitive))
        return QStringLiteral("연결 실패 (인터넷 확인)");
    if (s.compare(QStringLiteral("Invalid query"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("검색 거절 (Invalid query)");
    return s.size() > 40 ? s.left(40) + QChar(0x2026) : s;
}

} // namespace pts
