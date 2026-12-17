#pragma once
#include "online/lyricsLookup.hpp"
#include <QWidget>

class QLabel;
class QTableWidget;
class QPlainTextEdit;
class QAbstractButton;
class QProgressBar;
namespace fm::ui { class SegmentedControl; }

namespace hc::tag
{
    class TagView;
    class LookupTargets;
    struct TagRow;

    class LyricsPage final : public QWidget
    {
        Q_OBJECT
    public:
        explicit LyricsPage(TagView* View,QWidget* Parent);
        void Bind();
    private:
        enum class State { Pending, Searching, Found, Existing, Missing, Failed };
        struct Song {
            QString path_;
            online::Track track_;
            State state_=State::Pending;
            online::Lyrics result_;
            bool checked_=false,field_=false;
        };
        void reset();
        void stop();
        void search(bool Retry);
        void next();
        void showCandidates(QList<online::Lyrics> Items);
        void render(int Index);
        void updateActions();
        void current();
        void apply();
        bool writable(const Song& Song,const online::Lyrics& Result) const;
        QPointer<TagView> view_;
        online::LookupClient* client_;
        LookupTargets* targets_;
        QTableWidget* table_;
        QLabel *status_,*file_,*hint_,*existing_;
        QPlainTextEdit *preview_,*current_;
        QAbstractButton *find_,*retry_,*apply_;
        QProgressBar* progress_;
        fm::ui::SegmentedControl* destination_;
        QList<Song> songs_;
        QList<online::Lyrics> candidates_;
        QQueue<QString> queue_;
        QHash<QString,int> positions_;
        bool running_=false,ready_=false;
        int days_=0;
    };
}
