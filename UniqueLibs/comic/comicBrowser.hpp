#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFound.hpp"
#include "comicRidi.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QTimer>

class QGridLayout;
class QLabel;
class QLineEdit;
class QListWidget;
namespace fm::ui { class Button; class Label; class ProgressBar; }

namespace hc::comic
{
    // "리디북스에서 고르기": the user looks for the work on the site. The values of a page
    // go to the forms only with "이 작품 사용".
    class ComicBrowser final : public QDialog
    {
        Q_OBJECT
    public:
        // One work which needs a page. Several of them are shown beside the page.
        struct Subject
        {
            enum class State { Open, Used, Skipped };
            // "별빛 서점의 고양이", "CBZ 12개", "별빛 서점의 고양이 01–12권".
            QString title_, detail_, files_, query_;
            QUrl page_;
            WantedWork wanted_;
            State state_ = State::Open;
        };
        using Sender = std::function<void(const QJsonObject&)>;
        // Surface shows the site in a process of its own, Send tells it what to do.
        ComicBrowser(QWidget* Surface, Sender Send, QWidget* Parent = nullptr);
        void Open(QList<Subject> Subjects);
        // Reads the search results of one work once, without a window.
        void ReadSearch(const Subject& Wanted);
        bool Quiet() const { return quiet_; }
        // What the process tells.
        void Report(const QJsonObject& Message);
        int Current() const { return at_; }
        const QList<Subject>& Subjects() const { return subjects_; }
        const QList<FoundBook>& Books() const { return books_; }
    signals:
        void used(int Subject, const QList<hc::comic::FoundBook>& Books);
        void skipped(int Subject);
        // The end of ReadSearch: the results, or that a person has to look at the page.
        void results(const QList<hc::comic::FoundBook>& Books);
        void blocked(hc::comic::RidiPage::Kind Kind);
    protected:
        void showEvent(QShowEvent* Event) override;
    private:
        void go(int Subject);
        void open(const QUrl& Url);
        void enter();
        void take();
        void next();
        void refresh();
        void list();
        void read(const QUrl& Url, const QJsonObject& Values);
        Sender send_;
        QWidget* surface_;
        QList<Subject> subjects_;
        int at_ = 0;
        QUrl url_;
        RidiPage page_;
        // The work of the last pages, with the volumes the user opened.
        QList<FoundBook> books_;
        // An address which was read again already.
        QUrl again_;
        QString message_;
        bool loading_ = false, quiet_ = false;
        QTimer patience_;
        QWidget *side_, *facts_;
        QListWidget* works_;
        QLineEdit* address_;
        QLabel* icon_;
        fm::ui::Label *listHead_, *state_, *match_, *volumes_, *volumeHead_, *volumeHint_;
        QList<QPair<fm::ui::Label*, fm::ui::Label*>> rows_;
        fm::ui::ProgressBar* progress_;
        fm::ui::Button *back_, *forward_, *reload_, *use_, *skip_, *cancel_;
    };
}
