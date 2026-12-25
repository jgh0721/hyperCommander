#pragma once

/// 모듈
#include "resultDelegate.hpp"
#include "runtime/searchSession.hpp"

/// 외부 라이브러리
#include <fmfilelist/FileListView.h>

namespace hc::search
{
    class Strip;

    class ResultView final : public QWidget
    {
        Q_OBJECT
    public:
        ResultView(SearchSession* Session, const QJsonObject& Pages, const QJsonObject& Product, QWidget* Parent);
        void Sync(const SearchInput& Input, bool Service, qsizetype Steps = 0);
        void ResetSelection(bool Keep = false);
        // 목록을 다시 만들기 전에 선택과 맨 위 행을 적어 둔다. 다음 Sync가 되돌린다.
        void Remember();
        void Forget() { if (!moved_) kept_.reset(); }
        void Select(int Row, Qt::KeyboardModifiers Mods = {});
        void SetLines(int Lines);
        bool IsTwoLine() const { return delegate_->two_; }
        void Apply(const QJsonObject& Pages,const QJsonObject& Product);
        QFont HeaderFont() const { return header_; }
        void Toggle(int Column);
        void Fit(int Column);
        void ResetWidths();
        bool Visible(int Column) const;
        QList<int> Selected() const;
        int Current() const { return delegate_->current_; }
        QFont ListFont() const { return delegate_->name_; }
        int Pitch() const { return grid_->rowPitch(); }
        ResultModel* Model() const { return model_; }
        QRect Header(int Column) const;
        bool Navigate(QKeyEvent* Key);

    signals:
        void selectionChanged();
        void sortRequested(int Column, bool Descending);
        void contextRequested(int Column, QPoint Global);
        void command(QString Id);
        void preferencesChanged(QJsonObject Changes);

    protected:
        bool eventFilter(QObject* Object, QEvent* Event) override;
        void resizeEvent(QResizeEvent* Event) override;
        void paintEvent(QPaintEvent* Event) override;

    private:
        // 행이 밀리기 직전에 적어 두고, 새 목록에서 같은 PC의 같은 파일을 찾아 되돌린다.
        struct Mark {
            quint32 source_ = 0;
            QString path_;
            quint32 occurrence_ = 0;
            bool operator==(const Mark&) const = default;
        };
        struct Kept {
            QList<Mark> selection_;
            Mark current_, anchor_, top_;
            int inset_ = 0;
        };
        Mark markAt(int Row) const;
        void restore();
        void scrollTo(int Offset);
        void syncPeers();
        QJsonArray ratios() const;
        void layoutColumns();
        void requestPage();
        void visibleRows();
        Query query_;
        void saveWidths();
        QString widthKey() const;
        void drawHeader(QPainter& P);
        SearchSession* session_;
        ResultModel* model_;
        fm::filelist::FileListView* grid_;
        ResultDelegate* delegate_;
        Strip *head_, *foot_;
        QJsonObject list_;
        QFont header_;
        QList<int> widths_;
        QString left_, right_;
        std::optional<Kept> kept_;
        QHash<quint32,qsizetype> perPc_;
        qsizetype counted_ = 0;
        quint64 view_ = 0;
        int offset_ = -1;
        int anchor_ = -1, sort_ = 0, drag_ = -1, start_ = 0, original_ = 0;
        bool screen_ = false, descending_ = false, pending_ = false, many_ = false, moved_ = false;
    };
}
