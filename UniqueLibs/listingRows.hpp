#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/builtInFsModel.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractProxyModel>
#include <QDir>
#include <QFileInfo>

// Rows of a file list by path, for the popups which stay open while the list is read again.
namespace hc::ui
{
    template <class Grid> QString RowPath(const Grid& View, QModelIndex At)
    {
        while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(At.model())) At = Proxy->mapToSource(At);
        const auto* Model = View.BaseModel();
        if (!At.isValid() || At.model() != Model) return {};
        const auto Entry = Model->GetFileInfo(At);
        return Entry && Entry->Name_ != ".." ? QDir::fromNativeSeparators(Model->GetFileFullPath(At)) : QString();
    }
    template <class Grid> QModelIndex FindRow(const Grid& View, const QString& Path)
    {
        const auto* Model = View.BaseModel();
        const auto Name = QFileInfo(Path).fileName();
        for (int I = 0; Model && I < Model->rowCount(); ++I) {
            const auto At = Model->index(I, 0);
            if (Model->GetName(At) == Name && RowPath(View, At) == Path) return View.ViewIndex(At);
        }
        return {};
    }
}
