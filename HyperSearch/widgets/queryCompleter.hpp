#pragma once

/// 모듈
#include "core/completionModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QIcon>
#include <QWidget>

namespace hc::search
{
    class QueryCompleter final : public QWidget
    {
        Q_OBJECT
    public:
        explicit QueryCompleter(QWidget* Owner);
        static QRect Place(QRect Screen, QRect Field, QSize Size, int Offset);
        void Present(const QWidget* Field, const Suggestions& List, int Offset, bool Refresh);
        void SetCount(qsizetype Item, const QString& Value);
        bool Navigate(QKeyEvent* Event);
        struct Row {
            QRect heading_, line_, badge_, icon_, label_, highlight_;
            QIcon image_;
            QString count_;
        };
        const QList<Row>& Rows() const { return rows_; }
        const auto& Items() const { return items_; }
        int Current() const { return current_; }

    signals:
        void chosen(int Index);
        void dismissed();

    protected:
        void paintEvent(QPaintEvent*) override;
        void mousePressEvent(QMouseEvent* Event) override;
        void mouseMoveEvent(QMouseEvent* Event) override;
        bool eventFilter(QObject* Target, QEvent* Event) override;

    private:
        void choose(int Index);
        int hit(QPoint Pos) const;
        QList<Row> rows_;
        QList<Completion> items_;
        int current_ = 0;
    };
}
