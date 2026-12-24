#include "stdafx.h"
#include "comicLookup.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "../tag/online/servicePolicy.hpp"
#include "../tag/online/lookupClient.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicLookup, "hc.comic.lookup")

namespace hc::comic
{
    namespace
    {
        tag::online::Service Of(LookupPort::Service Id) { return Id == LookupPort::Service::Kmas ? tag::online::Service::KMAS : tag::online::Service::YES24; }
    }

    OnlineLookup::OnlineLookup(QString Config, std::function<int()> Days) : config_(std::move(Config)), days_(std::move(Days)) {}
    bool OnlineLookup::Ready(Service Id) const { return tag::online::LookupClient::Shared(config_)->Connected(Of(Id)); }
    void OnlineLookup::Request(Service Id, const QString& Path, bool Image, QObject* Owner, Handler Done)
    {
        tag::online::Query Ask{Of(Id), Path}; Ask.days_ = days_ ? days_() : 30; Ask.image_ = Image;
        tag::online::LookupClient::Shared(config_)->Request(std::move(Ask), Owner, [Done = std::move(Done)](tag::online::Reply Reply) {
            // Nothing found is an answer, not a failure.
            if (Reply.error_ == "tag-online-missing") Done(QByteArrayLiteral("{\"success\":false,\"errorCode\":\"SEARCH_001\"}"), {});
            else Done(Reply.data_, Reply.error_);
        });
    }
    void OnlineLookup::Cancel(QObject* Owner) { tag::online::LookupClient::Shared(config_)->CancelAll(Owner); }
}
