#pragma once
#include "indexCatalog.hpp"
#include "service/queryAccess.hpp"

namespace hc::index
{
    inline std::optional<quint64> IndexedPathValue(IndexCatalog& Catalog, const QString& Path, bool Attributes,
        const std::shared_ptr<service::QueryAccess>& Caller, const std::atomic_bool& Stop)
    {
        for (const auto& View : Catalog.snapshot()) {
            if (!View || !View->base_) continue;
            const auto& Root = View->base_->Root();
            const bool AtRoot = !Path.compare(Root, Qt::CaseInsensitive);
            if (!AtRoot && !Path.startsWith(Root.endsWith('/') ? Root : Root + '/', Qt::CaseInsensitive)) continue;
            std::optional<SearchRow> Row;
            if (AtRoot) Row = SearchRow{Root, 0, 0, FILE_ATTRIBUTE_DIRECTORY};
            else {
                for (const auto& R : View->sorted_) if (!Path.compare(R.path_, Qt::CaseInsensitive)) { Row = R; break; }
                if (!Row) {
                    const auto I = View->base_->Locate(Path);
                    if (I && !View->hidden_.contains(*I)) Row = View->base_->Row(*I);
                }
            }
            if (!Row || (Caller && !(AtRoot ? Caller->CanList(Path) : Caller->Allows(*Row)))) continue;
            if (Attributes) return Row->attributes_;
            if (!(Row->attributes_ & FILE_ATTRIBUTE_DIRECTORY) || (Row->attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
            if (!Caller) {
                return View->Folder(Path);
            }
            if (!Caller->CanList(Path)) return {};
            quint64 Bytes = 0;
            // Filter each descendant before adding its bytes to a service-mode folder size.
            SearchRequest Under{"", "everything", Path};
            View->base_->Select(Under, Stop, View->hidden_, View->sorted_, [&](const SearchRow& R) {
                if (!(R.attributes_ & FILE_ATTRIBUTE_DIRECTORY) && Caller->Allows(R)) Bytes += R.size_;
                return false;
            });
            if (Stop) return {};
            return Bytes;
        }
        return {};
    }
}
