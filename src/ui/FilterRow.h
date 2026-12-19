// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/ItemParser.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;

namespace pts {

class ToggleLabel;

constexpr int kFilterValueWidth = 42;
constexpr int kFilterColumnSpacing = 4;

// 옵션 한 줄: [타입][등급 P1/S1][옵션 문구(누르면 검색에 넣고 뺌)][롤%][합산][최소][최대]
class FilterRow : public QWidget {
    Q_OBJECT
public:
    explicit FilterRow(QWidget* parent = nullptr);

    void setMod(const ParsedMod& m, bool compactCluster = false);
    void apply(ParsedMod& m) const; // UI 값 -> ParsedMod
    void setChecked(bool on);
    bool isChecked() const;
    bool isCheckable() const;
    // 전체 체크 대상 (원본: 색 없는 줄만. 분열은 일반 옵션 취급)
    bool canSelectAll() const { return isCheckable() && (m_color.isEmpty() || m_color == QStringLiteral("fractured")); }

    QLineEdit* minEdit() const { return m_min; }
    QLineEdit* maxEdit() const { return m_max; }

    // 게임 글씨 색 (옵션 종류별)
    static QColor modColor(const QString& colorKey);

signals:
    void changed();
    void rememberToggled(bool checked); // 우클릭 -> 자동 체크 목록

protected:
    void changeEvent(QEvent* e) override;

private:
    QComboBox* m_type;
    QLabel* m_tier;
    ToggleLabel* m_text;
    QLabel* m_roll;
    QCheckBox* m_res;
    QLineEdit* m_min;
    QLineEdit* m_max;
    QString m_color;
    bool m_optionStat = false;
    bool m_remembered = false;
    bool m_unmatched = false;
};

// 아이템 속성 한 줄 (레어도 / 아이템 레벨 / 퀄리티 / 방어도 ...): 옵션 줄과 같은 열에
// [이름 (종류+등급 열)][값 (옵션 글자 열, 누르면 켜고 끔)][최소][최대]  또는  [이름][값][콤보]
class PropRow : public QWidget {
    Q_OBJECT
public:
    explicit PropRow(QWidget* parent = nullptr);

    void setLabel(const QString& name, const QString& value);
    void setChecked(bool on); // changed 안 냄
    bool isChecked() const;
    void setCheckable(bool on);
    void setColor(const QColor& c);
    // 최소/최대 대신 (레어도·타락 콤보 등). minWidth 88 = 최소+최대 칸 폭이라 오른쪽 끝이 숫자 줄과 맞음
    void setExtra(QWidget* w, int minWidth = 128);
    // 값 칸을 누를 수 없는 상태 글자로 (타락됨 / 두 번 타락 / 삿된 고유 ...). 빈 글자면 칸만 남김
    void setStatus(const QString& text, const QColor& color);
    void setEditsVisible(bool min, bool max);
    void setValues(const OptDouble& mn, const OptDouble& mx, double rowValue);
    OptDouble minValue() const;
    OptDouble maxValue() const;
    QLineEdit* minEdit() const { return m_min; }
    QLineEdit* maxEdit() const { return m_max; }
    void setLabelWidth(int w);      // 이름 칸 폭 (2열 배치에서 값 시작 위치 맞춤)
    int naturalLabelWidth() const;  // 이름 글자 폭

signals:
    void changed();

protected:
    bool eventFilter(QObject* o, QEvent* e) override; // 이름을 눌러도 켜고 끔
    void changeEvent(QEvent* e) override;

private:
    QLabel* m_name;
    ToggleLabel* m_text;
    QLineEdit* m_min;
    QLineEdit* m_max;
    QWidget* m_extra = nullptr;
    int m_extraMinWidth = 0;
};

} // namespace pts
