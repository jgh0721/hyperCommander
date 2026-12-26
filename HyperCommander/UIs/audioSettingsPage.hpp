#pragma once

/// 고유 라이브러리
#include "UniqueLibs/audio/loudness.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
namespace fm::ui { class SegmentedControl; class Switch; }

namespace hc::ui
{
    class AudioSettingsPage final : public QWidget
    {
        Q_OBJECT
    public:
        explicit AudioSettingsPage( QWidget* Parent );
        void SetChanged( std::function<void()> Callback ) { changed_ = std::move( Callback ); }
        void Load( const QJsonObject& Audio, bool OpenInternally );
        QJsonObject Save( QJsonObject Audio ) const;
        bool OpenInternally() const;

    private:
        QWidget* normalizationCard( QWidget* Parent );
        void refreshNormalization();
        void showEvent( QShowEvent* Event ) override;
        void refreshHistory( bool Clear );
        bool historyBusy_ = false;
        void changed() { if( changed_ ) changed_(); }

        QCheckBox *openInternally_ = nullptr, *autoNext_ = nullptr, *animate_ = nullptr, *network_ = nullptr;
        QLineEdit* extensions_ = nullptr;
        QSpinBox* limit_ = nullptr;
        fm::ui::Switch* normalize_ = nullptr;
        QComboBox* method_ = nullptr;
        fm::ui::SegmentedControl *target_ = nullptr, *scope_ = nullptr;
        QLabel *methodHelp_ = nullptr, *targetHelp_ = nullptr, *scopeHelp_ = nullptr, *networkHelp_ = nullptr;
        QLabel* count_ = nullptr;
        QPushButton* clear_ = nullptr;
        // 직접 측정에서는 곡으로 표시해도 태그에 쓸 단위는 보존한다.
        audio::NormalizeScope tagScope_ = audio::NormalizeScope::Auto;
        std::function<void()> changed_;
    };
}
