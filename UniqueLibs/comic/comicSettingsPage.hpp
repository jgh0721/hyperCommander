#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicSettings.hpp"
#include "comicName.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>

class QComboBox;
class QLineEdit;
class QTableWidget;
namespace fm::ui { class Button; class Label; class Switch; }

namespace hc::comic
{
    class NameParts;
    // The risk of the direct lookup, asked once.
    QString DirectNotice();

    // "만화 정보" of the tag settings. Shows and collects the values; the settings window saves them.
    class ComicSettingsPage final : public QWidget
    {
        Q_OBJECT
    public:
        explicit ComicSettingsPage(QWidget* Parent = nullptr);
        void Load(const ComicSettings& Settings);
        // What the page does not show stays as it is in Base.
        ComicSettings Store(ComicSettings Base) const;
    signals:
        void edited();
        void servicesRequested();
    private:
        void askDirect(int Index);
        QComboBox* choice(const char* Name, const QStringList& Texts, const QList<int>& Values);
        fm::ui::Switch* toggle(const char* Name, const QString& Text);
        fm::ui::Switch *menu_, *cover_, *summary_, *pages_, *rating_, *keepTime_;
        QComboBox *single_, *several_, *afterEnter_, *finder_, *ridi_, *certain_, *volume_, *count_, *direction_, *existing_, *rar_, *keepDays_;
        NameRules rules_;
        bool notice_ = false;
    };

    // Shows how names are read, tries one name, and keeps the words of the user.
    class ComicRulesDialog final : public QDialog
    {
        Q_OBJECT
    public:
        explicit ComicRulesDialog(const NameRules& Rules, QWidget* Parent = nullptr);
        NameRules Rules() const;
        // The name to try first.
        void Try(const QString& Name);
        QString Reading() const;
        bool eventFilter(QObject* Of, QEvent* Event) override;
    private:
        void refresh();
        void fit(QTableWidget* One);
        QLineEdit *name_, *drop_, *folders_;
        NameParts* parts_;
        fm::ui::Label* reading_;
        QTableWidget *table_, *score_;
    };
}
