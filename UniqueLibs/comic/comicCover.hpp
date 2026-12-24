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
#include <QDialog>
#include <QSet>
#include <QTimer>

class QLabel;
class QListWidget;
class QTableWidget;
namespace fm::ui { class Button; class Label; }

namespace hc::comic
{
    // JPEG, PNG or WebP as it is; another format is stored as PNG. No value: not a picture.
    std::optional<BookCover> MakeCover(const QByteArray& Bytes);

    // A cover a service found. Its picture is loaded when the row is chosen.
    struct CoverOffer
    {
        QString service_, title_;
        std::function<void(QObject* Owner, std::function<void(const QByteArray&)> Done)> load_;
    };

    // "표지 넣기": a picture which becomes the first page.
    class CoverDialog final : public QDialog
    {
        Q_OBJECT
    public:
        CoverDialog(const BookItem& Book, QList<CoverOffer> Offers, QWidget* Parent = nullptr);
        const std::optional<BookCover>& Cover() const { return cover_; }
        void AddFile(const QString& Path);
    private:
        struct Entry { CoverOffer offer_; std::optional<BookCover> cover_; bool loading_ = false, failed_ = false, own_ = false; };
        void choose(int Row);
        void present(int Row);
        void refresh();
        BookItem book_;
        QList<Entry> entries_;
        std::optional<BookCover> cover_;
        QSize first_;
        QLabel* picture_;
        fm::ui::Label *facts_, *smaller_, *order_, *none_;
        QListWidget* list_;
        QTableWidget* pages_;
        fm::ui::Button* add_;
    };

    // "표지로 쓸 쪽 고르기": small pictures of the pages, read as they come into view.
    class PagePicker final : public QDialog
    {
        Q_OBJECT
    public:
        PagePicker(const BookItem& Book, int Current, QWidget* Parent = nullptr);
        ~PagePicker() override;
        int Chosen() const;
    private:
        void load();
        BookItem book_;
        QListWidget* list_;
        QTimer wait_;
        QSet<int> asked_;
        std::stop_source stop_;
        bool busy_ = false;
    };
}
