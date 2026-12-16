#include "stdafx.h"
#include "tagFields.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "UniqueLibs/fileBatchOperations.hpp"
#include "metaService.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::columns {
    namespace {
        FieldValues missing(ValueState State, const QString& Reason)
        {
            const auto Value = CellValue::Missing(State, Reason);
            return {{"__error",Value},{"tag.title",Value},{"tag.photo.taken",Value}};
        }

        CellValue cell(const QString& Id, const QList<meta::TagValue>& Values)
        {
            if (Values.isEmpty()) return CellValue::Missing(ValueState::Error,"tag-result");
            const auto& First = Values.first().value_;
            if (std::holds_alternative<QString>(First)) {
                QStringList Parts;
                for (const auto& V : Values) {
                    const auto* Text = std::get_if<QString>(&V.value_);
                    if (!Text) return CellValue::Missing(ValueState::Error,"tag-type");
                    Parts.append(*Text);
                }
                return CellValue::Ready(Parts.join("; "));
            }
            if (Values.size()!=1) return CellValue::Missing(ValueState::Error,"tag-type");
            if (const auto* N = std::get_if<qint64>(&First)) {
                auto Value = CellValue::Ready(*N);
                if (Id=="tag.duration" || Id=="tag.video.duration") {
                    const auto Sec = *N/1000;
                    return Value.WithDisplay(QStringLiteral("%1:%2").arg(Sec/60).arg(Sec%60,2,10,QChar('0')));
                }
                return Value;
            }
            if (const auto* V = std::get_if<double>(&First)) return CellValue::Ready(*V);
            if (const auto* V = std::get_if<QDateTime>(&First)) return CellValue::Ready(*V);
            return CellValue::Missing(ValueState::Unsupported);
        }
    }

    FieldValues TagCells(const meta::ReadResult& Result, const QStringList& Projection)
    {
        if (Result.state_!=meta::ReadState::Hit) {
            const auto State = Result.state_==meta::ReadState::Unsupported ? ValueState::Unsupported :
                Result.state_==meta::ReadState::Denied ? ValueState::Denied :
                Result.state_==meta::ReadState::Miss || Result.state_==meta::ReadState::Stale ? ValueState::Pending : ValueState::Error;
            if (State==ValueState::Unsupported) return missing(State,{});
            return missing(State,Result.errorCode_.isEmpty() ? "tag-result" : Result.errorCode_);
        }
        const auto Absent = Result.truncated_ ? CellValue::Missing(ValueState::Error,meta::error::Limit)
            : CellValue::Missing(ValueState::Empty);
        FieldValues Values;
        if (Projection.isEmpty()) Values.insert("__error",Absent);
        else for (const auto& Id : Projection) Values.insert(Id,Absent);
        for (auto It=Result.fields_.cbegin(); It!=Result.fields_.cend(); ++It)
            if (IsTagField(It.key())) Values.insert(It.key(),cell(It.key(),It.value()));
        for (const QString Prefix : {"tag.photo.","tag.video."}) {
            const auto W = Values.value(Prefix+"width").Raw().toLongLong();
            const auto H = Values.value(Prefix+"height").Raw().toLongLong();
            if (W>0 && H>0 && W<=INT64_MAX/H)
                Values.insert("tag.resolution",CellValue::Ready(W*H).WithDisplay(QStringLiteral("%1 × %2").arg(W).arg(H)));
        }
        return Values;
    }

    FieldValues ReadTagFields(const QString& Path, const QString& Config, std::stop_token Stop, TagReadStats* Stats,
        const filetools::Entry* Expected)
    {
        if (Stats) *Stats = {};
        const auto Service = meta::Service::Shared(Config);
        if (!Service) return missing(ValueState::Unsupported,"tag-disabled");
        meta::Request Request{Path};
        if (Expected) {
            if (Expected->identity_.isEmpty() || Expected->directory_) return missing(ValueState::Error,"tag-changed");
            Request = {Path,Expected->identity_,Expected->size_,Expected->modified_};
        }
        const auto Ticket = Service->RequestBatch({Request},{},Stop).first();
        while (Ticket.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready)
            if (Stop.stop_requested()) return missing(ValueState::Pending,meta::error::Cancelled);
        const auto& Reply = Ticket.get();
        if (Stats) *Stats = {Reply.calls_,Reply.initialized_,Reply.released_,Reply.cached_,Reply.stored_};
        return TagCells(Reply.result_);
    }
}
