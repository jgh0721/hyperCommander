#pragma once

/// 모듈
#include "facetCounter.hpp"
#include "searchHistory.hpp"

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Search.hpp"

namespace hc::search
{
    struct Preferences {
        QJsonObject pages_ = defaults::search::Settings();
        SearchHistory history_;
        Facets facets_ = DefaultFacets();
        QJsonObject ToJson() const;
        static std::optional<Preferences> Parse(const QJsonObject& Object);
    };

    class SearchSettings
    {
    public:
        enum class LoadResult { FirstRun, Loaded, Recovered, Failed };
        explicit SearchSettings(QString FileName) : path_(std::move(FileName)) {}
        static QString FileName(const QStringList& Arguments, const QString& ExecutableDir);
        // 최초 실행에만 HC가 제공한 화면·고정폭 글꼴, 입력 지연과 숨김 설정을 복사한다.
        LoadResult Load(const QJsonObject& HcValues = {});
        const Preferences& Current() const { return current_; }
        Preferences& Draft() { return draft_; }
        void Cancel() { draft_ = current_; }
        bool Apply();
        QString Path() const { return path_; }
        QString Preserved() const { return preserved_; }
        // 이번 세션의 Windows 등록 상태다. JSON이나 적용 초안에 저장하지 않는다.
        struct Registration {
            bool registered_ = false, logonFailed_ = false;
            QString error_;
        };
        Registration& Runtime() { return runtime_; }
        const Registration& Runtime() const { return runtime_; }

    private:
        QString path_, preserved_;
        Preferences current_, draft_;
        Registration runtime_;
        bool loaded_ = false;
    };
}
