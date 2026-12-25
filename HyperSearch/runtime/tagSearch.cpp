#include "stdafx.h"
#include "tagSearch.hpp"

/// 고유 라이브러리
#include "UniqueLibs/meta/tagSettings.hpp"
#include "UniqueLibs/remote/indexTags.hpp"

namespace hc::search
{
    bool SupportsTags(const index::SearchCapabilities& Caps)
    {
        constexpr int Required = index::propsWire::Page | index::propsWire::Search | index::propsWire::Query;
        return (Caps.props_ & Required) == Required;
    }

    TagLookup OpenTagReader(const QString& Pipe, const QString& Config, const QJsonObject& Settings)
    {
        if (index::RemotePipe(Pipe)) {
            return [Pipe](const QStringList& Paths, const QStringList& Fields, std::stop_token Stop) {
                return remote::IndexTags(Pipe, Paths, Fields, Stop);
            };
        }
        if (Pipe.isEmpty()) {
            if (!Settings.isEmpty() && !meta::TagsEnabled(Settings)) return {};
            return TagReader(meta::Service::Shared(Config, Settings));
        }
        // 명시적인 시험용 파이프는 제품의 태그 저장소나 기본 색인기에 연결하지 않는다.
        meta::ServiceOptions Options;
        Options.indexPipe_ = Pipe;
        Options.memoryOnly_ = true;
        return TagReader(std::make_shared<meta::Service>(QString{}, Options));
    }
}
