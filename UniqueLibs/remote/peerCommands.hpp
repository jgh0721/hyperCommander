#pragma once

/// 고유 라이브러리
#include "peerJobs.hpp"
#include "pcDestination.hpp"
/// 공통 라이브러리
#include "commonLibs/plugins/archiveCreation.hpp"

class QAction;

namespace hc::remote::panel
{
    // 파일이나 폴더를 바꾸는 명령인지. 읽기만 허용한 PC에서는 이 명령을 끈다.
    bool ChangesFiles(const QString &Command);
    // 읽기만 허용한 PC의 위치면 그 이유. 바꿀 수 있거나 다른 PC가 아니면 비어 있다.
    QString ReadOnlyReason(const QString &PathText);
    QString ReadOnlyReason(const storage::Locator &At);
    // 이 위치에서 명령을 쓸 수 없는 이유. 읽기만 허용한 PC와, 그 PC의 압축 파일 안에서 할 수 없는 일을 함께 본다.
    QString BlockedReason(const storage::Locator &At, const QString &Command);
    // 명령을 켜거나 끈다. 읽기만 허용해서 끈 명령은 설명 글로 이유를 보이고, 다시 켤 때 원래 글로 되돌린다.
    void EnableCommand(QAction *Command, const QString &Id, bool Enabled, const QString &Denied);

    // Servers를 켜면 연결된 SSH 서버의 폴더도 '이름:/폴더'로 받는다.
    ResolvePc DestinationResolver(const storage::Locator &Source, const storage::Locator &Initial, bool Servers = false);
    // 대상 칸에서 고른 위치. 이 PC의 폴더면 비어 있다.
    std::optional<storage::Locator> Chosen(const PcDestination &At);
    QString FolderOnPc(const storage::Locator &At);
    std::optional<storage::Locator> OnPc(const QString &Pc, const QString &Path);
    // 압축 파일 안이면 그 압축 파일이 든 폴더.
    storage::Locator Outside(storage::Locator At);

    // 작업이 끝난 뒤 다시 읽을 폴더. 지난번 실행에서 이어진 작업은 이 기록만 남아 있다.
    std::vector<storage::Locator> ChangedFolders(const operations::JobMetadata &Meta);

    // 같은 PC의 폴더에 압축을 푼다. Destination은 OnPc로 얻은 위치다.
    struct ExtractChoice
    {
        storage::Locator destination_;
        QString conflict_, pattern_;
        bool separate_ = true, paths_ = true;
    };
    PeerWork ExtractWork(const storage::Locator &From, std::vector<storage::EntrySnapshot> Sources,
                         std::shared_ptr<storage::ISelectionManifest> Selection, const ExtractChoice &Choice);
    // 압축 만들기. 그 PC에 없는 형식이거나 출력 위치가 올바르지 않으면 비어 있다.
    std::optional<PeerWork> ArchiveWork(const storage::Locator &From, const plugins::ArchiveCreateRequest &Request,
                                        std::shared_ptr<storage::ISelectionManifest> Selection, std::optional<storage::Password> Secret);
} // namespace hc::remote::panel
