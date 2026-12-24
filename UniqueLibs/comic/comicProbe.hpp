#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicStore.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>
#include <functional>
#include <stop_token>

namespace hc::comic
{
    // What a menu tells about an archive or a folder.
    struct Probed
    {
        int pages_ = 0;
        bool info_ = false, strip_ = false;
        // The format takes a ComicInfo.xml inside.
        bool writable_ = true;
        // A password or damage: only the name is known.
        bool failed_ = false;
        // A folder without pages of its own: the comic files below it, and the ones with a
        // document. -1: too many to look into for a menu.
        int books_ = 0, infos_ = 0;
        bool operator==(const Probed&) const = default;
    };
    // A comic by its suffix. Everything else needs a look inside.
    bool IsComicName(const QString& Name);
    // Pictures in a row and hardly anything else.
    bool HoldsPages(const Book& Source);
    Probed ProbeBook(const QString& Path, storage::OperationContext Context = {}, std::shared_ptr<plugins::IArchiveBackend> Backend = {});

    // Calls Take for the files below a folder until it returns false. Links are not followed:
    // one of them could lead back to a folder above.
    bool EachFile(const QString& Folder, const std::function<bool(const QString& Path)>& Take);

    // Reads several books away from the menu. Results arrive on the thread of the owner.
    class ComicProbe final : public QObject
    {
    public:
        using Found = std::function<void(int Index, const Probed& Value)>;
        explicit ComicProbe(Found Report, QObject* Parent = nullptr) : QObject(Parent), report_(std::move(Report)) {}
        // Never waits for a reader: a slow share ends on its own.
        ~ComicProbe() override { stop_.request_stop(); }
        void Start(QList<std::pair<int, QString>> Items);
    private:
        Found report_;
        std::stop_source stop_;
    };
}
