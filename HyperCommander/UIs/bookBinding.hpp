#pragma once

/// UIs
#include "bookService.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QElapsedTimer>
#include <QPointer>
#include <functional>

namespace hc::books
{
    QString BookCaption(const QString& Title, const Volume& Part);
    QString BookTitle(const Work& Item, const Volume& Part);
    const Volume* Selected(const Work& Item, const QString& Id = {});
    const Work* Lookup(const Listing& Items, const QString& WorkId, const QString& VolumeId);

    // 한 번 연 권 하나의 수명이다. 탭을 옮겨도 같은 binding을 쓰고 다른 권에는 재사용하지 않는다.
    class BookBinding final : public QObject
    {
    public:
        BookBinding(BookService& Service, Work Item, Volume Part, bool Preview, QObject* Owner);
        ~BookBinding() override;
        void Configure();
        void Receive(const QJsonObject& State);
        bool AllowsCommand(const QString& Id) const;
        void Flush();
        // 탭이 사라진 뒤에도 마지막 위치의 저장 결과를 기다린다.
        struct Save { RequestId pending_ = 0; bool failed_ = false; };
        std::shared_ptr<const Save> LastSave() const { return save_; }
        void Stop();
        void Restart();
        QJsonObject View() const;
        const Volume& Part() const { return part_; }
        const Work& Item() const { return item_; }
        bool Preview() const { return preview_; }
        std::function<void(QJsonObject)> send_;
        std::function<void(QString,int)> acknowledge_;
        std::function<void(QString,int)> action_;
        std::function<void(QString)> command_;
        std::function<void()> saved_;
        std::function<void(QString)> failed_;
    private:
        void schedule();
        std::shared_ptr<Save> save_ = std::make_shared<Save>();
        QPointer<BookService> service_;
        Work item_;
        Volume part_;
        QString binding_;
        bool preview_, private_, stopped_ = false, dirty_ = false;
        int seq_ = 0, event_ = 0, savedPage_ = -1;
        QJsonObject position_, config_;
        RequestId coverId_ = 0;
        QString coverKey_, cover_;
        QElapsedTimer last_;
        QTimer timer_;
    };
}
