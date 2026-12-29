#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "bookTypes.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
#include <variant>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QImage>
#include <QObject>
#include <QSize>

namespace hc::books
{
    using RequestId = quint64;

    struct SuggestFolders {};
    struct FindVolume { QString volumeId_, path_; };
    struct CacheUsage {};
    struct Scan { Folder folder_; bool preview_ = false; QString editedVolumeId_; };
    struct Cover { QString key_; QSize pixels_; };
    struct SetReading { QString volumeId_; Reading reading_; };
    struct SetReadings { QList<SetReading> items_; };   // 사용자 일괄 변경과 되돌리기
    struct ShelfItems { QString shelfId_; QStringList add_, remove_; };
    struct Rate { QString workId_; int rating_ = 0; };
    struct EditMetadata { QString volumeId_; Metadata metadata_; };
    struct SetCover { QString volumeId_, imagePath_; };
    struct FixSeries { QString series_; QHash<QString, QString> numbersByVolume_; };
    struct RemoveShelf { QString shelfId_; };
    struct HideVolumes { QStringList volumeIds_; bool hidden_ = true; };
    struct Relocate { QString volumeId_, path_; };
    struct ImportHistory {};
    struct ClearCovers {};
    struct ExportLibrary { QString path_; };
    struct ImportLibrary { QString path_; };

    using Change = std::variant<SetReading, Rate, EditMetadata, SetCover, FixSeries, Shelf, RemoveShelf,
                                HideVolumes, Relocate, ImportHistory, ClearCovers, ExportLibrary, ImportLibrary,
                                ShelfItems, SetReadings>;
    using Request = std::variant<Settings, Query, SuggestFolders, FindVolume, CacheUsage, Scan, Cover, Change>;

    class Library : public QObject
    {
        Q_OBJECT

    public:
        using QObject::QObject;

        // 호출자는 요청 번호를 받은 뒤에만 응답을 받는다. 취소도 finished로 끝난다.
        virtual RequestId Submit( Request Value ) = 0;
        virtual void Cancel( RequestId Id ) = 0;

    signals:
        void found( RequestId Id, Work Value );
        void cacheMeasured( RequestId Id, qint64 Bytes );
        void suggested( RequestId Id, QList<FolderSuggestion> Folders );
        void listed( RequestId Id, Listing Value );
        void coverReady( RequestId Id, QString Key, QImage Image );
        void scanChanged( RequestId Id, ScanStatus Status );
        void changed( quint64 Revision, QStringList WorkIds );
        void finished( RequestId Id, QString Error );
    };

    // 작업 큐와 저장소의 수명은 Parent가 소유한다. 실제 구현은 코어에서 제공한다.
    [[nodiscard]] Library* CreateLibrary( Paths Locations, QObject* Parent );
}
