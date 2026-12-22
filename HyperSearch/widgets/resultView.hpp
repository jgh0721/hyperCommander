#pragma once

/// 모듈
#include "resultDelegate.hpp"
#include "runtime/indexSession.hpp"

/// 외부 라이브러리
#include <fmfilelist/FileListView.h>

namespace hc::search
{
    class Strip;

    class ResultView final : public QWidget
    {
        Q_OBJECT
    public:
        ResultView(IndexSession* Session, const QJsonObject& Pages, const QJsonObject& Product, QWidget* Parent);
        void Sync(const SearchInput& Input, bool Service, qsizetype Steps = 0);
        void ResetSelection();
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
        void layoutColumns();
        void requestPage();
        void visibleRows();
        Query query_;
        void saveWidths();
        QString widthKey() const;
        void drawHeader(QPainter& P);
        IndexSession* session_;
        ResultModel* model_;
        fm::filelist::FileListView* grid_;
        ResultDelegate* delegate_;
        Strip *head_, *foot_;
        QJsonObject list_;
        QFont header_;
        QList<int> widths_;
        QString left_, right_;
        int anchor_ = -1, sort_ = 0, drag_ = -1, start_ = 0, original_ = 0;
        bool screen_ = false, descending_ = false, pending_ = false;
    };
}
