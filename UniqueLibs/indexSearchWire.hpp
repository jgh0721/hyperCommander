#pragma once
#include "commonLibs/index/indexProtocol.hpp"
#include <QByteArray>
#include <QList>
#include <QString>
#include <optional>
#include <cstring>

namespace hc::index
{
    struct SearchRow {
        QString path_;
        quint64 size_;
        quint64 modified_;
        quint32 attributes_;
    };
    enum class SortColumn : quint8 { Name, Path, Size, Modified };
    struct SearchRequest {
        QString text_, match_, scope_;
        quint32 offset_ = 0;
        quint32 limit_ = 1000;
        quint64 revision_ = 0;
        SortColumn sort_ = SortColumn::Name;
        bool descending_ = false;
        quint32 sdkFlags_ = 0; // Internal flags of an Everything compatibility request.
    };
    struct SearchPage {
        quint64 total_ = 0;
        QList<SearchRow> rows_;
        quint64 revision_ = 0;
        // 본문 검색의 건수가 아직 후보 기준 추정치인가("약 N건"). 추정치도 total_ ≥ 이 페이지 행 수를 지킨다.
        bool approximate_ = false;
    };
    namespace wire
    {
        template<typename T>
        void Append(QByteArray& Bytes, T Value) { Bytes.append(reinterpret_cast<const char*>(&Value), sizeof(T)); }
        inline void AppendText(QByteArray& Bytes, const QString& Value)
        {
            const auto Text = Value.toUtf8();
            Append(Bytes, quint32(Text.size()));
            Bytes.append(Text);
        }
        template<typename T>
        bool Take(QByteArrayView& Bytes, T& Value)
        {
            if (Bytes.size() < qsizetype(sizeof(T))) return false;
            std::memcpy(&Value, Bytes.data(), sizeof(T));
            Bytes = Bytes.sliced(sizeof(T));
            return true;
        }
        inline bool TakeText(QByteArrayView& Bytes, QString& Value)
        {
            quint32 Size = 0;
            if (!Take(Bytes, Size) || Size > Bytes.size() || Size > 131072) return false;
            if (!Bytes.first(Size).isValidUtf8()) return false;
            Value = QString::fromUtf8(Bytes.first(Size));
            Bytes = Bytes.sliced(Size);
            return !Value.contains(QChar::Null);
        }

        inline QByteArray Encode(const SearchRequest& Request)
        {
            QByteArray Out;
            AppendText(Out, Request.text_); AppendText(Out, Request.match_); AppendText(Out, Request.scope_);
            Append(Out, Request.offset_); Append(Out, Request.limit_); Append(Out, Request.revision_);
            if (Request.sort_ != SortColumn::Name || Request.descending_) {
                Append(Out, quint8(Request.sort_));
                Append(Out, quint8(Request.descending_));
            }
            return Out;
        }
        inline std::optional<SearchRequest> DecodeRequest(QByteArrayView Bytes)
        {
            SearchRequest R;
            if (!TakeText(Bytes, R.text_) || !TakeText(Bytes, R.match_) || !TakeText(Bytes, R.scope_)
                || !Take(Bytes, R.offset_) || !Take(Bytes, R.limit_) || !Take(Bytes, R.revision_) || !R.limit_ || R.limit_ > 1000) return {};
            if (!Bytes.empty()) {
                quint8 Column, Descending;
                if (!Take(Bytes, Column) || !Take(Bytes, Descending) || !Bytes.empty()
                    || Column > quint8(SortColumn::Modified) || Descending > 1) return {};
                R.sort_ = SortColumn(Column);
                R.descending_ = Descending != 0;
            }
            const auto Parts = R.match_.split(':');
            const bool Korean = Parts.front() == "korean";
            const auto Kind = Korean ? Parts.value(1) : Parts.front();
            if ((Kind != "starts" && Kind != "contains" && Kind != "ends" && Kind != "endstem" && Kind != "content" && Kind != "syntax" && Kind != "everything" && !(Kind == "props" && !Korean)) || Parts.size() > (Korean ? 3 : 1)) return {};
            if (Parts.size() == 3) {
                bool Ok = false;
                const int At = Parts[2].toInt(&Ok);
                if (!Ok || At < -1 || At >= R.text_.size()) return {};
            }
            return R;
        }
        // 페이지 꼬리의 선택 필드. 근사 건수일 때만 붙이므로 정확한 페이지는 예전과 바이트가 같다.
        inline constexpr quint8 PageApproximate = 0x01;
        inline QByteArray Encode(const SearchPage& Page)
        {
            QByteArray Out;
            Append(Out, Page.total_); Append(Out, Page.revision_);
            const auto CountAt = Out.size();
            Append(Out, quint32(0));
            quint32 Written = 0;
            const qsizetype Tail = Page.approximate_ ? qsizetype(sizeof(quint8)) : 0;
            for (const auto& Row : Page.rows_) {
                const auto Path = Row.path_.toUtf8();
                if (Out.size() + Path.size() + 24 + Tail > MaxPayload) break;
                Append(Out, quint32(Path.size())); Out.append(Path);
                Append(Out, Row.size_); Append(Out, Row.modified_); Append(Out, Row.attributes_);
                ++Written;
            }
            std::memcpy(Out.data() + CountAt, &Written, sizeof(Written));
            if (Page.approximate_) Append(Out, PageApproximate);
            return Out;
        }
        inline std::optional<SearchPage> DecodePage(QByteArrayView Bytes)
        {
            SearchPage Page;
            quint32 Count = 0;
            if (!Take(Bytes, Page.total_) || !Take(Bytes, Page.revision_) || !Take(Bytes, Count) || Count > 1000 || Count > Page.total_) return {};
            for (quint32 I = 0; I < Count; ++I) {
                SearchRow Row{};
                if (!TakeText(Bytes, Row.path_) || !Take(Bytes, Row.size_) || !Take(Bytes, Row.modified_) || !Take(Bytes, Row.attributes_)) return {};
                Page.rows_.append(std::move(Row));
            }
            if (!Bytes.empty()) {
                // 알려진 꼬리는 1바이트 표시 하나뿐이다. 모르는 비트나 남는 바이트는 손상으로 본다.
                quint8 Flags = 0;
                if (!Take(Bytes, Flags) || !Bytes.empty() || (Flags & ~PageApproximate) || !Flags) return {};
                Page.approximate_ = Flags & PageApproximate;
            }
            return Page;
        }
    }
}
