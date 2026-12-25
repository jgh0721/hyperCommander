#pragma once

/// 모듈
#include "resultModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QStyledItemDelegate>

namespace hc::search
{
    class ResultDelegate final : public QStyledItemDelegate
    {
    public:
        ResultDelegate(QWidget* View, ResultModel* Model);
        void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Cell) const override;
        static QRect Icon(QRect Cell, bool Two)
        {
            const int Size = Two ? 48 : 24;
            return {Cell.x()+8,Cell.y()+(Cell.height()-Size)/2,Size,Size};
        }
        static int TextLeft(QRect Image, bool Two) { return Image.right()+1+(Two ? 8 : 6); }
        QFont name_, meta_, mono_;
        // 격자의 칸 순서에 놓인 열. 격자는 모델의 열 순서를 바꾸지 못한다.
        QList<int> order_;
        // 연결이 끊긴 PC. 그 PC의 행만 흐리게 그린다.
        QSet<quint32> lost_;
        QSet<int> selection_;
        int current_ = -1, last_ = ResultModel::Attributes;
        bool two_ = false, dim_ = false, highlight_ = true;
    private:
        void text(QPainter& P, QRect Area, QString Value, bool Folder, const index::SnippetRow* Snippet = nullptr) const;
        void snippet(QPainter& P, QRect Area, int Row) const;
        QWidget* view_;
        ResultModel* model_;
        QHash<QString,QPair<QColor,QColor>> colors_;
    };
}
