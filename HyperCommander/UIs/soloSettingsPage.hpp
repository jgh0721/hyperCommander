#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QWidget>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
namespace fm::ui { class Switch; }

namespace hc::ui
{
// 설정 › 파일 패널 › 단독 모드. 값은 general.solo 에 둔다.
class SoloSettingsPage final : public QWidget
{
    Q_OBJECT
  public:
    explicit SoloSettingsPage( QWidget* Parent = nullptr );

    // General 은 설정의 general 전체다. 다른 버전이 쓴 값이면 보여 주기만 하고 고치지 않는다.
    void        Load( const QJsonObject& General );
    void        Store( QJsonObject& General ) const;

  protected:
    void        showEvent( QShowEvent* Event ) override;

  signals:
    void        edited();
    void        keyboardRequested();

  private:
    // 키는 이 창의 키보드 화면에서 막 바꿨을 수 있어 보일 때마다 다시 읽는다.
    void        showKeys();

    fm::ui::Switch*  doubleClick_ = nullptr;
    fm::ui::Switch*  remember_ = nullptr;
    QComboBox*       columns_ = nullptr;
    QComboBox*       placement_ = nullptr;
    QLabel*          keys_ = nullptr;
    std::vector<std::pair<QString, QCheckBox*>> targets_;
    bool             writable_ = true;
};
}
