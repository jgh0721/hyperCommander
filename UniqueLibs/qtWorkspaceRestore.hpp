#pragma once
#include "qtWorkspaceState.hpp"
#include "UniqueLibs/remote/storageRoute.hpp"
#include <QSharedPointer>
class CFSModel;
namespace nsHC { class CFileSystemT; }
// Captures approved configuration on the GUI thread; provider work is async.
void RestoreWorkspaceLocation(CFSModel* Model, const hc::workspace::TabState& Tab, QSharedPointer<nsHC::CFileSystemT> Native = {});
// 연결된 서버의 압축 파일 안을 연다. 실패하면 이유를 Failed 로 알리고 안내 자리는 그대로 둔다.
void RestoreRemoteArchive(CFSModel* Model, const hc::storage::Locator& Target, const hc::remote::StorageRoute& Route,
    std::function<void(const hc::storage::Error&)> Failed);
