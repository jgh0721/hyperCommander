#pragma once
#include "commonLibs/storage/storage.hpp"
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <memory>
#include <optional>
#include <vector>

// Windows 휴지통 폴더( X:\$Recycle.Bin\<SID> )의 저장 형식. 셸 확장을 부르지 않고 디스크의 기록을 직접 읽는다.
// $R… 는 지운 항목 자체, 같은 꼬리표의 $I… 는 원래 경로 · 크기 · 지운 시각이다.
namespace hc::recycle
{
    // 모든 드라이브의 휴지통을 뜻하는 셸 위치.
    inline constexpr auto ShellLocation = "::{645FF040-5081-101B-9F08-00AA002F954E}";

    // 목록 항목( EntrySnapshot::hints_ )에 붙이는 표시 정보.
    inline constexpr auto OriginalHint = "recycleOriginal";   // 원래 전체 경로( 모르면 없다 )
    inline constexpr auto DeletedHint = "recycleDeletedMs";   // 지운 시각( UTC, ms )
    inline constexpr auto SizeHint = "recycleSize";           // $I 에 적힌 크기( 폴더의 크기 표시에 쓴다 )
    inline constexpr auto OwnerHint = "recycleOwner";         // 다른 사용자의 휴지통에서만: 지운 사용자
    // 관리자 권한 도우미가 목록과 함께 보내는 $I 의 내용( base64 ). 일반 권한으로는 이 파일을 열 수 없다.
    inline constexpr auto RecordHint = "recycleRecord";
    inline constexpr qint64 RecordHintLimit = 8192;

    struct InfoRecord
    {
        int version_ = 2;                 // 1: Vista–8.1, 2: Windows 10 이후
        quint64 size_ = 0;
        qint64 deletedUtcMs_ = 0;
        QString originalPath_;
    };
    std::optional<InfoRecord> ParseInfo(const QByteArray& Bytes);
    QByteArray EncodeInfo(const InfoRecord& Record);
    // 파일을 열어 읽는다. 형식이 틀리거나 열 수 없으면 값이 없다.
    std::optional<InfoRecord> ReadInfo(const QString& InfoPath);
    // $R 경로의 기록. 읽어 둔 것이 있으면 디스크를 보지 않는다( 화면 스레드에서 쓴다 ).
    std::optional<InfoRecord> KnownInfo(const QString& ContentPath);

    // "$RABC123.txt" → "$IABC123.txt" ( 전체 경로도 받는다 ). 휴지통 항목 이름이 아니면 빈 문자열이다.
    QString InfoPath(const QString& ContentPath);
    bool IsContentName(QStringView Name);
    bool IsInfoName(QStringView Name);

    // 이 프로세스를 실행한 사용자의 SID.
    const QString& CurrentSid();
    // "C:\" → "C:\$Recycle.Bin"
    QString BinRoot(const QString& VolumeRoot);
    // 내 항목이 놓이는 폴더. "C:\" → "C:\$Recycle.Bin\<내 SID>"
    // FAT32 · exFAT 에는 권한이 없어 Windows 가 사용자 폴더 없이 $Recycle.Bin 바로 아래에 둔다.
    QString OwnFolder(const QString& VolumeRoot);

    // 경로가 휴지통 안의 어디인지. 드라이브 루트 바로 아래( 또는 내 SID 폴더가 있는 곳 )의 $Recycle.Bin 만 휴지통으로 본다.
    struct Place
    {
        enum class Kind { None, Root, User, Item, Inside };
        Kind kind_ = Kind::None;
        QString volume_;                  // "C:\"
        QString sid_;                     // User 이상
        bool shared_ = false;             // 사용자 폴더가 없는 드라이브( FAT32 · exFAT )의 항목
        QString item_;                    // Item · Inside: "$RABC123.txt" 의 전체 경로
        QString inner_;                   // Inside: 항목 아래의 상대 경로
        bool Own() const;                 // 내 SID 폴더이거나 그 안( 사용자를 나누지 않는 드라이브는 모두 내 것이다 )
        // 휴지통 보기로 여는 폴더인가( $Recycle.Bin 자체 또는 내 SID 폴더 ).
        bool IsView() const { return kind_ == Kind::Root || (kind_ == Kind::User && Own()); }
        QString RootPath() const;         // "C:\$Recycle.Bin"
    };
    Place Locate(const QString& Path);
    bool IsShellBin(const hc::storage::Locator& At);

    // 휴지통이 있는 볼륨의 루트. 문자가 없는 볼륨은 탑재 폴더를 쓴다. 네트워크 · 광학 드라이브는 묻지 않는다.
    QStringList BinVolumes();

    struct Item
    {
        hc::storage::EntrySnapshot entry_;  // 위치는 $R 경로, 이름은 원래 이름
        QString contentPath_, infoPath_;
        std::optional<InfoRecord> info_;    // 없으면 원래 이름을 모른다
        // 관리자 권한 도우미가 읽은 $I 항목. 내 권한으로는 다시 조회할 수 없어 지울 때 그대로 쓴다.
        std::shared_ptr<hc::storage::EntrySnapshot> infoEntry_;
    };
    struct Listing
    {
        std::vector<Item> items_;
        QStringList orphanInfo_;            // 짝이 없는 $I
        int unknown_ = 0;                   // 원래 이름을 모르는 $R
        bool exists_ = false;               // 폴더가 있는가( 아무것도 지우지 않은 드라이브에는 없다 )
    };
    // SID 폴더 하나를 읽는다. Reader 는 로컬 공급자다. 폴더가 없으면 빈 목록이다.
    hc::storage::Result<Listing> ReadFolder(hc::storage::IStorageProvider& Reader, const QString& Folder,
        const hc::storage::OperationContext& Context);

    // 원래 이름과 위치로 표시 정보를 채운다. 이름을 모르면 디스크 이름을 그대로 둔다.
    void Describe(hc::storage::EntrySnapshot& Entry, const std::optional<InfoRecord>& Info);
    QString OriginalPath(const hc::storage::EntrySnapshot& Entry);
    std::optional<qint64> DeletedUtcMs(const hc::storage::EntrySnapshot& Entry);
    std::optional<quint64> RecordedSize(const hc::storage::EntrySnapshot& Entry);
    // 휴지통 안의 경로를 사람이 읽는 이름으로 바꾼다: "휴지통\배포 이전\a.txt". 다른 경로는 그대로다.
    QString DisplayPath(const QString& Path);
    // 휴지통 항목의 원래 이름. 휴지통 항목이 아니거나 모르면 빈 문자열이다. 방금 지운 항목은 읽어 둔 이름을 돌려준다.
    QString OriginalName(const QString& ContentPath);
    // 경로의 마지막 이름. 원래 경로는 존재하지 않을 수 있어 문자열로만 계산한다.
    QString LeafName(const QString& Path);
    QString ParentFolder(const QString& Path);

    // 이름이 같은 항목을 함께 꺼낼 때 하나도 잃지 않게 "이름 (2).txt" 로 나눈다. 순서를 유지한다.
    // Folder 가 다르면 겹치지 않는 것으로 본다.
    struct OutputName { QString folder_, name_; bool directory_ = false; };
    void MakeUnique(std::vector<OutputName>& Names);
    // 다른 프로그램이 붙여넣거나 놓을 때 쓸 이름( CFSTR_FILENAMEMAPW ). 휴지통 항목이 하나도 없으면 비어 있다.
    QByteArray FileNameMap(const QStringList& Paths);
    // 다른 프로그램이 가져간 항목의 $I 를 지운다. 항목이 그대로 있으면 두고, 하나라도 지웠으면 참이다.
    bool ForgetTaken(const QStringList& ContentPaths);

    // 되돌린 항목의 권한을 새 위치의 폴더에서 다시 상속한다. 직접 준 권한과 상속을 끊은 설정은 바꾸지 않는다. 오류 코드를 돌려준다.
    unsigned long InheritPermissions(const QString& Path);
}
