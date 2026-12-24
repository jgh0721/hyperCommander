#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicSession.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmwidgets/CalloutFrame.h>
#include <QPointer>

class CGridView;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QScrollArea;
namespace fm::ui { class Button; class Label; class SegmentedControl; }

namespace hc::comic
{
    class BookNotice;
    class ComicForm;
    class ComicNotice;
    class ComicFinder;
    class FinderBar;
    class FinderResults;
    // One book beside its row in the list: look at the values, correct them, save.
    class ComicPopup final : public fm::ui::CalloutFrame
    {
        Q_OBJECT
    public:
        ComicPopup(std::shared_ptr<ComicSession> Session, CGridView* Grid, const QString& Path);
        const std::shared_ptr<ComicSession>& Session() const { return session_; }
        // Beside the row of the file.
        void Place();
        // Closes without a question: the session goes on in another place.
        void Leave();
        ComicForm* Form() const { return form_; }
        ComicNotice* Notice() const { return notice_; }
        FinderBar* Finder() const { return bar_; }
        FinderResults* Results() const { return results_; }
        // A window of the program would close the popup. It comes back with the same values.
        void Suspend();
        void Resume();
    signals:
        void settingsRequested();
        void placeRequested(hc::comic::OpenPlace Where);
        void openRequested(const QString& Path);
        void xmlRequested(const QString& Path);
    protected:
        void closeEvent(QCloseEvent* Event) override;
        void keyPressEvent(QKeyEvent* Event) override;
    private:
        const BookItem* book() const { return session_->Item(path_); }
        void refresh();
        void fit();
        void readCover();
        void save(int Step);
        void saved(const QStringList& Done, const QStringList& Failed);
        void message(const QString& Text, bool Bad);
        void askPassword(const QString& Path);
        QString adjacent(int Step) const;
        void updateOrdinal();
        std::shared_ptr<ComicSession> session_;
        ComicFinder* finder_;
        FinderBar* bar_;
        FinderResults* results_;
        QPointer<CGridView> grid_;
        QString path_, next_, coverOf_, ordinalText_;
        QLabel* cover_;
        fm::ui::Label *title_, *detail_, *hint_, *ordinal_;
        fm::ui::SegmentedControl* places_;
        QWidget* chips_;
        QHBoxLayout* chipRow_;
        QScrollArea* scroll_;
        ComicForm* form_;
        ComicNotice* notice_;
        BookNotice* messages_;
        fm::ui::Button *close_, *save_;
        bool prompting_ = false, leaving_ = false, focused_ = false, advancing_ = false, everything_ = false, asked_ = false;
    };
    // The inputs of the popup, from the settings; the seven usual ones without a choice.
    QList<Key> PopupKeys(const QStringList& Names = {});
}
