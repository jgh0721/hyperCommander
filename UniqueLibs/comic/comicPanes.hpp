#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicForm.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QSet>
#include <fmstyle/ThemeTokens.h>

class QScrollArea;
namespace fm::ui { class SegmentedControl; }

namespace hc::comic
{
    // The message which stops the user first, with its buttons. Every place shows the same one.
    class BookNotice final : public QObject
    {
        Q_OBJECT
    public:
        enum class Now { None, Failed, Damaged, Storing, Problem, Nested };
        BookNotice(ComicSession* Session, ComicNotice* View);
        // For the selected books. The buttons stay while the message is the same.
        Now Refresh();
    signals:
        void passwordRequested(const QString& Path);
        void xmlRequested(const QString& Path);
        void saveRequested();
        // The user goes on in the form.
        void continued();
    private:
        void single(const BookItem& Book, Now Which);
        void several(Now Which, const QList<const BookItem*>& Books);
        ComicSession* session_;
        ComicNotice* view_;
        QSet<QString> kept_;
        QString shown_;
    };

    // "CBZ에 넣기", "저장", "4개에 넣기".
    QString SaveCaption(const ComicSession& Session);
    // "바뀐 항목 13개", "바뀌는 파일 4개 · 바뀐 값 없음 1개".
    QString ChangeText(const ComicSession& Session);
    // What a save does to this book: "새로 넣기", "빈 항목 채우기".
    QString EffectText(const ComicSession& Session, const BookItem& Item);
    // Moves the typed texts into the session and saves the selected books. A text
    // which is not allowed gets the focus and Refuse the reason.
    // RAR books cannot hold the document: a new CBZ or an XML file beside them. False: not now.
    bool AskRar(QWidget* Parent, ComicSession& Session);
    bool SaveSelected(ComicSession& Session, const QList<ComicForm*>& Forms, const std::function<void(const QString&)>& Refuse);
    // "…에 저장하지 않은 변경이 있습니다. 저장하시겠습니까?"
    QString UnsavedText(const QStringList& Paths);
    // Asks about unsaved changes of all books; false keeps the place open. The changes are gone or saved afterwards.
    // Thrown: discarded books are listed there and keep their changes. The caller reverts them once the place really closes.
    bool LeaveSession(QWidget* Parent, ComicSession& Session, QStringList* Thrown = nullptr);
    // F5, F6 and F8 copy, move and delete the files of the active panel. Not from inside a form.
    bool KeepFileKeys(QEvent* Event);
    // The buttons "팝업 · 패널 아래 · 반대 패널".
    fm::ui::SegmentedControl* MakePlaces(OpenPlace Now, QWidget* Parent);

    // A strip of a token colour with a line at its upper or lower edge.
    class ComicBand final : public QWidget
    {
    public:
        enum class Edge { None, Top, Bottom };
        ComicBand(fm::style::Token Fill, Edge Line, QWidget* Parent = nullptr) : QWidget(Parent), fill_(Fill), line_(Line) {}
    protected:
        void paintEvent(QPaintEvent* Event) override;
    private:
        fm::style::Token fill_;
        Edge line_;
    };

    class ComicFinder;
    class FinderBar;
    class FinderResults;
    // Below the list of a panel: eight inputs beside each other for the selected books.
    class ComicBar final : public QWidget
    {
        Q_OBJECT
    public:
        explicit ComicBar(std::shared_ptr<ComicSession> Session, QWidget* Parent = nullptr);
        const std::shared_ptr<ComicSession>& Session() const { return session_; }
        ComicForm* Form() const { return form_; }
        ComicNotice* Notice() const { return notice_; }
        FinderBar* Finder() const { return bar_; }
        FinderResults* Results() const { return results_; }
        // "만화 정보 바뀜 4개", empty without a change.
        QString Status() const;
        void Save();
        void FocusForm();
        void ShowMore(bool On);
    signals:
        void placeRequested(hc::comic::OpenPlace Where);
        void closeRequested();
        void xmlRequested(const QString& Path);
        void statusChanged();
        void heightChosen(int Height);
        void settingsRequested();
    protected:
        bool event(QEvent* Event) override;
        bool eventFilter(QObject* Object, QEvent* Event) override;
        void paintEvent(QPaintEvent* Event) override;
    private:
        void refresh();
        std::shared_ptr<ComicSession> session_;
        ComicFinder* finder_;
        FinderBar* bar_;
        FinderResults* results_;
        QWidget* grip_;
        fm::ui::Label *detail_, *state_, *empty_;
        fm::ui::SegmentedControl* places_;
        fm::ui::Button *more_, *revert_, *save_;
        QScrollArea* scroll_;
        ComicForm* form_;
        ComicNotice* notice_;
        BookNotice* messages_;
        QString refused_;
        // The height the user chose. A low panel shows less of it, so the list stays usable.
        void fit();
        int pressed_ = -1, before_ = 0, wanted_ = 0;
        bool all_ = false, asked_ = false;
        // Where the keyboard was when the form should have got it, but its books were not read yet.
        QPointer<QWidget> early_;
        QStringList earlyFor_;
    };
}
