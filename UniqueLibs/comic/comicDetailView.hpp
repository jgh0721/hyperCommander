#pragma once

/// 모듈
/// UIs
#include "HyperCommander/UIs/Components/cmpView.hpp"
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicPanes.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

class QHBoxLayout;
class QStackedWidget;
class QTabBar;

namespace hc::comic
{
    class PageTab;
    class ComicFinder;
    class MatchTab;
    class VolumeTable;
    class XmlTab;
    // A tab of the other panel: everything about the selected books of the source panel.
    class ComicDetailView final : public CViewT
    {
        Q_OBJECT
    public:
        enum class Tab { Match, Info, Pages, Xml };
        // Place: the name of the source panel.
        ComicDetailView(std::shared_ptr<ComicSession> Session, const QString& Place, QWidget* Parent = nullptr);
        const std::shared_ptr<ComicSession>& Session() const { return session_; }
        // The panels changed places. Empty: the source panel is closed.
        void SetPlace(const QString& Place) { if (std::exchange(place_, Place) != Place) refresh(); }
        void ShowTab(Tab Which);
        Tab CurrentTab() const;
        void Save();
        void Commit();
        // Asks about unsaved changes. Released once the session goes on in another place.
        // Thrown: see LeaveSession.
        bool RequestClose(QStringList* Thrown = nullptr);
        void Release() { released_ = true; }
        QString StatusLeft() const;
        QString StatusRight() const;
        ComicNotice* Notice() const { return notice_; }
        ComicInput* InputFor(Key Id) const;
        MatchTab* Match() const { return match_; }
        VolumeTable* Volumes() const { return volumes_; }
        PageTab* Pages() const { return pages_; }
        XmlTab* Xml() const { return xml_; }

        void EnsureKeyboardFocusOnView() const override;
        void ApplyColorScheme(const TyColorScheme& Colors) override;
    signals:
        void placeRequested(hc::comic::OpenPlace Where);
        void editRequested(const QString& Path);
        void statusChanged();
        void settingsRequested();
        void rulesRequested();
        void shown();
    protected:
        void showEvent(QShowEvent* Event) override;
        bool event(QEvent* Event) override;
    private:
        QWidget* makeSingle();
        QWidget* makeSeveral();
        void refresh();
        void readCover();
        void addCover();
        void act();
        void pickPage();
        QList<ComicForm*> forms() const;
        std::shared_ptr<ComicSession> session_;
        QString place_;
        bool released_ = false;
        fm::ui::Label *title_, *detail_, *note_, *state_, *empty_, *coverPage_;
        fm::ui::SegmentedControl* places_;
        QTabBar* tabs_;
        QStackedWidget *stack_, *info_;
        QLabel *cover_, *check_;
        QList<ComicForm*> single_, several_;
        fm::ui::Button *pick_, *insert_, *revert_, *save_;
        QHBoxLayout* covers_ = nullptr;
        ComicFinder* finder_;
        MatchTab* match_;
        // The first tab was chosen for the books, or by the user.
        bool settled_ = false, asked_ = false;
        // The keyboard waits on the tabs until the books are read.
        mutable bool early_ = false;
        VolumeTable* volumes_;
        PageTab* pages_;
        XmlTab* xml_;
        ComicNotice* notice_;
        BookNotice* messages_;
        QString refused_, coverOf_;
    };
}
