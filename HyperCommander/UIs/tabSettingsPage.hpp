#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class QComboBox;
namespace fm::ui { class Switch; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QJsonObject>
#include <QWidget>

namespace hc::ui
{
// 설정 › 파일 패널 › 탭. 값은 general.tabs 와 general.newTabPosition 에 둔다.
class TabSettingsPage final : public QWidget
{
    Q_OBJECT
public:
    explicit TabSettingsPage( QWidget* Parent = nullptr );

    // General 은 설정의 general 전체다. 다른 버전이 쓴 값이면 보여 주기만 하고 고치지 않는다.
    void Load( const QJsonObject& General );
    void Store( QJsonObject& General ) const;

signals:
    void edited();

private:
    // 설정 이름과 고르는 칸. 값은 항목의 데이터다.
    QHash<QString, QComboBox*> choices_;
    QComboBox*                 position_ = nullptr;
    QComboBox*                 closedCount_ = nullptr;
    fm::ui::Switch*            openExisting_ = nullptr;
    fm::ui::Switch*            switcher_ = nullptr;
    bool                       writable_ = true;
};
}
