#include "stdafx.h"
#include "facetCounter.hpp"

/// 모듈
#include "querySyntax.hpp"

namespace hc::search
{
    Facets DefaultFacets(const QList<QPair<QString, QString>>& Volumes)
    {
        FacetGroup Locations{"vol", "위치", "path", "위치"};
        for (const auto& [Drive, Name] : Volumes)
            Locations.options_.append({Drive, Drive + "  " + Name, Drive + "\\"});
        return {Locations,
            {"kind", "종류", "ext", "종류", true, {
                {"dir", "폴더", "folder:"}, {"doc", "문서", "ext:pdf;docx;xlsx;pptx;hwp;hwpx;txt;md"},
                {"img", "이미지", "ext:jpg;png;gif;webp;heic"}, {"audio", "오디오", "ext:mp3;flac;wav;m4a"},
                {"video", "동영상", "ext:mp4;mkv;avi;mov"}, {"arc", "압축", "ext:zip;7z;rar;gz"},
                {"exe", "실행 파일", "ext:exe;msi;bat;cmd"}, {"code", "코드 · 데이터", "ext:cpp;hpp;h;json;rst;ini;db"}}},
            {"date", "수정한 날짜", "dm", "수정", false, {
                {"today", "오늘", "dm:today"}, {"thisweek", "이번 주", "dm:thisweek"},
                {"thismonth", "이번 달", "dm:thismonth"}, {"thisyear", "올해", "dm:thisyear"},
                {"lastyear", "작년", "dm:lastyear"}}},
            {"size", "크기", "size", "크기", true, {
                {"<10kb", "10 KB 미만", "size:<10kb"}, {"10kb..1mb", "10 KB – 1 MB", "size:10kb..1mb"},
                {"1mb..16mb", "1 – 16 MB", "size:1mb..16mb"},
                {"16mb..128mb", "16 – 128 MB", "size:16mb..128mb"},
                {">=128mb", "128 MB 이상", "size:>=128mb"}}},
            {"attr", "속성", "attrib", "속성", true, {
                {"h", "숨김", "attrib:h"}, {"r", "읽기 전용", "attrib:r"}, {"s", "시스템", "attrib:s"}}}};
    }

    QString FacetCounts::Display(const QString& Group, const QString& Option) const
    {
        return QString::number(counts_.value(Group).value(Option)) + (partial_ ? "+" : "");
    }

    void FacetCounter::Toggle(const QString& Group, const QString& Option)
    {
        for (const auto& G : groups_) {
            if (!G.enabled_ || G.id_ != Group) continue;
            for (const auto& O : G.options_) {
                if (!O.enabled_ || O.id_ != Option) continue;
                auto& Values = selected_[Group];
                if (!Values.remove(Option)) {
                    if (!G.multi_) Values.clear();
                    Values.insert(Option);
                }
                if (Values.empty()) selected_.remove(Group);
                return;
            }
        }
    }

    FacetCounts FacetCounter::Count(const QList<index::SearchRow>& Rows, bool Complete) const
    {
        struct Item {
            QString group_, key_;
            index::SearchExpression test_;
            bool selected_, size_;
            std::optional<quint32> source_;
            qsizetype count_ = 0;
        };
        QList<Item> Items;
        qsizetype Required = 0;
        for (const auto& G : groups_) {
            if (!G.enabled_) continue;
            const auto Current = selected_.value(G.id_);
            if (!Current.empty()) ++Required;
            for (const auto& O : G.options_)
                if (O.enabled_) Items.append({G.id_, O.id_, index::SearchExpression(O.expression_, true),
                    Current.contains(O.id_), G.id_ == "size", O.source_});
        }
        FacetCounts Counts;
        Counts.partial_ = !Complete;
        Counts.rows_.reserve(Rows.size());
        QVarLengthArray<qsizetype, 32> Hits;
        for (qsizetype I = 0; I < Rows.size(); ++I) {
            const auto& Row = Rows[I];
            const auto Name = FileName(Row.path_);
            Hits.clear();
            QStringView Last;
            qsizetype Passed = 0;
            for (qsizetype J = 0; J < Items.size(); ++J) {
                const auto& Item = Items.at(J);
                if (Item.source_ && *Item.source_ != Row.source_) continue;
                if ((Item.size_ && (Row.attributes_ & FILE_ATTRIBUTE_DIRECTORY)) || !Item.test_.Matches(Name, Row)) continue;
                Hits.append(J);
                if (Item.selected_ && Last != Item.group_) { Last = Item.group_; ++Passed; }
            }
            // 모두 통과하면 모든 일치 항목을 센다. 한 묶음만 빠지면 그 묶음만 자기 조건을 제외한다.
            if (Passed == Required) {
                Counts.rows_.append(I);
                for (auto J : Hits) ++Items[J].count_;
            } else if (Passed + 1 == Required) {
                for (auto J : Hits) {
                    auto& Item = Items[J];
                    if (!selected_.contains(Item.group_)) continue;
                    if (std::none_of(Hits.begin(), Hits.end(), [&](auto K) {
                        return Items[K].selected_ && Items[K].group_ == Item.group_;
                    })) ++Item.count_;
                }
            }
        }
        for (const auto& Item : Items) Counts.counts_[Item.group_][Item.key_] = Item.count_;
        return Counts;
    }
}
