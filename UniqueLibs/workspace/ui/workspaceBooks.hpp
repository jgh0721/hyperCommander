#pragma once

/// 고유 라이브러리
#include "UniqueLibs/workspace/layoutTree.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QJsonObject>

namespace hc::ui::workspace
{
    inline void SizeBookPanels(hc::workspace::PanelLayout& Layout)
    {
        Layout.MoveHandle({}, 57, QRect(0, 0, 100, 100), 0, [](const QString&) { return QSize(); });
    }

    inline QJsonObject BookSystem(bool Shelf, bool Resume)
    {
        QJsonObject View{{"kind", Shelf ? "books.shelf" : "books.info"}, {"version", 1}};
        if (Shelf && Resume) View["resumeLast"] = true;
        return View;
    }

    // 닫힌 워크스페이스도 같은 자료를 쓴다. 카드 갱신을 위해 책장을 열지 않는다.
    class BookSummary
    {
    public:
        void Add(const QJsonObject& View, bool Active, bool Current)
        {
            if (View["hc.book.volumeId"].toString().isEmpty()) return;
            ++count_;
            const int Rank = Active ? (Current ? 2 : 1) : 0;
            const auto Title = View["hc.book.title"].toString();
            if (Rank <= rank_ || Title.isEmpty()) return;
            rank_ = Rank;
            title_ = Title;
            page_ = View["hc.book.page"].toInt(-1);
        }

        QString Text() const
        {
            if (title_.isEmpty()) return {};
            const auto Title = page_ < 0 ? title_ : QCoreApplication::translate("BookSummary", "%1 %2쪽").arg(title_).arg(qint64(page_) + 1);
            return QCoreApplication::translate("BookSummary", "%1 · 연 책 %2권").arg(Title).arg(count_);
        }
    private:
        QString title_;
        int count_ = 0, rank_ = -1, page_ = -1;
    };
}
