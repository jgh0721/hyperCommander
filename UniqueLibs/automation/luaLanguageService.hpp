#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/document/completion/completionPopup.hpp"
/// 공통 라이브러리
#include "commonLibs/scripting/scriptCatalog.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QStringList>

namespace hc::automation
{
    struct Problem
    {
        int offset_, length_;
        QString message_, fix_;
        bool warning_ = false;
        QString original_;
    };
    struct Suggestion
    {
        QString prefix_, owner_;
        QList<document::CompletionDisplayItem> items_;
    };
    struct Call
    {
        const script::ApiEntry* entry_ = nullptr;
        int argument_ = 0, offset_ = 0;
    };
    enum class GeneratedState { Ordinary, Generated, Modified };

    class LuaLanguageService
    {
    public:
        explicit LuaLanguageService(std::span<const script::ApiEntry> Entries = script::Catalog) : entries_(Entries) {}
        static GeneratedState Generated(const QString& Source);
        static QString FieldType(const QString& Key);
        static QString Provider(const QString& Key);
        static QString Signature(const script::ApiEntry& Api);
        static QString Help(const script::ApiEntry& Api);
        const script::ApiEntry* Find(const QString& Name) const;
        QList<Problem> Diagnose(const QString& Source, bool Rule) const;
        Suggestion Complete(const QString& Before, const QStringList& RawFields) const;
        Call Tip(const QString& Before) const;
        QString Symbol(const QString& Source, int Cursor) const;
    private:
        std::span<const script::ApiEntry> entries_;
    };
}
