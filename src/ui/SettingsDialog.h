// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "core/Config.h"

#include <QDialog>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace pts {

class CheckedStore;
struct GameDb;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    using StatTextFn = std::function<QString(const QString& statKey)>;

    SettingsDialog(const Config& cfg, const GameDb* dbs, CheckedStore* checked, StatTextFn statText,
                   const QString& versionInfo, const QString& appUpdateText = QString(), QWidget* parent = nullptr);

    Config result() const;
    void setAppUpdateFinished(const QString& buttonText);
    void setDataUpdateFinished(int game);
    // 창이 열린 동안 데이터가 바뀌면 리그 목록을 다시 채움.
    // 사용자가 직접 고른 리그가 새 목록에 있으면 유지하고, 아니면 앱이 고친 리그(appLeague)를 따름
    void refreshLeagues(int game, const GameDb& db, const QString& appLeague);

signals:
    void updateDataRequested(int game); // 0 = poe1, 1 = poe2
    void appUpdateRequested();          // 프로그램 업데이트 확인/설치 버튼

private:
    void addShortcutRow(const Shortcut& s);
    void fillLeagues(QComboBox* c, const GameDb& db, const QString& current);
    void refreshChecked();

    Config m_cfg;
    CheckedStore* m_checked;
    StatTextFn m_statText;

    QComboBox* m_game;
    QComboBox* m_league1;
    QComboBox* m_league2;
    QComboBox* m_server;
    QComboBox* m_status;
    QCheckBox* m_fallbackDirectTrade;
    QComboBox* m_currency1; // 가격 화폐 PoE1
    QComboBox* m_currency2; // 가격 화폐 PoE2
    QComboBox* m_beforeDay;
    QComboBox* m_listCount;
    QSpinBox* m_priceMin;
    QSpinBox* m_statRange;
    QCheckBox* m_collapse;
    QSpinBox* m_timeout;
    QSpinBox* m_dataAge;
    QCheckBox* m_autoPrice;
    QCheckBox* m_autoPriceRefresh;
    QCheckBox* m_exchangeSearch;
    QComboBox* m_popupPos;
    QSpinBox* m_popupFontScale;
    QSpinBox* m_popupOpacity;
    QCheckBox* m_outsideClose;
    QCheckBox* m_clipWatch;
    QCheckBox* m_runAsAdmin;
    QComboBox* m_ocrEngine;
    QCheckBox* m_ocrDebugSave;
    QCheckBox* m_unique;
    QCheckBox* m_pseudo;
    QCheckBox* m_totalres;
    QCheckBox* m_updates;
    QComboBox* m_appUpdate;
    QCheckBox* m_redirect;
    QComboBox* m_corrupt;
    QLineEdit* m_byType;
    QPushButton* m_appUpdateBtn = nullptr;
    QPushButton* m_dataBtn[2] = {nullptr, nullptr};
    QTableWidget* m_shortcuts;
    QListWidget* m_checkedList;
};

} // namespace pts
