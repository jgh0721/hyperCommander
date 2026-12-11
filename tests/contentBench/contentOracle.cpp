#include "stdafx.h"
#include "contentOracle.hpp"

/// 고유 라이브러리
#include "UniqueLibs/koreanSearchPattern.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QtEndian>
#include <algorithm>
#include <memory>

namespace hc::index::content::bench
{
    namespace
    {
        QJsonDocument loadJson(const char* Name)
        {
            QFile File(QStringLiteral(":/hc/content/") + QLatin1StringView(Name));
            return File.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(File.readAll()) : QJsonDocument{};
        }

        // 제품 계획기와 독립된 전수 검사를 유지한다. 초성은 해당 글자만 넓히고 문장부호는 그대로 비교한다.
        class Scanner
        {
        public:
            explicit Scanner(const QStringList& Queries, ContentBoundary Boundary) : answers_(Queries.size())
            {
                for (const auto& Query : Queries) {
                    auto Needle = OracleNormalize(Query);
                    QString Regex;
                    qsizetype Literal = 0;
                    for (qsizetype I = 0; I < Needle.size(); ++I) {
                        const int Cho = quickfind::ChoseongIndex(Needle[I]);
                        if (Cho >= 0) {
                            Regex += QRegularExpression::escape(Needle.mid(Literal, I - Literal));
                            Regex += quickfind::ChoseongAtom(Cho);
                            Literal = I + 1;
                        }
                    }
                    QRegularExpression Pattern;
                    if (Boundary != ContentBoundary::None) {
                        auto Exact = quickfind::KoreanSearchPattern(Needle, QStringLiteral("contains"));
                        if (Boundary == ContentBoundary::WordStart) Exact.prepend(QStringLiteral("(?<![^\\s\\p{P}])"));
                        if (Boundary == ContentBoundary::WordEnd) Exact.append(QStringLiteral("(?![^\\s\\p{P}])"));
                        Pattern.setPattern(Exact);
                    } else if (Literal) {
                        Regex += QRegularExpression::escape(Needle.mid(Literal));
                        Pattern.setPattern(Regex);
                    }
                    queries_.push_back({std::move(Needle), std::move(Pattern)});
                }
            }

            void Add(quint32 Id, const QString& Body)
            {
                for (size_t I = 0; I < queries_.size(); ++I) {
                    const auto& Query = queries_[I];
                    if (Query.needle_.isEmpty()) continue;
                    const bool Match = Query.pattern_.pattern().isEmpty() ? Body.contains(Query.needle_)
                        : Query.pattern_.match(Body).hasMatch();
                    if (Match) answers_[I].push_back(Id);
                }
            }

            Answers Take() { return std::move(answers_); }

        private:
            struct Query { QString needle_; QRegularExpression pattern_; };
            std::vector<Query> queries_;
            Answers answers_;
        };
    }

    std::optional<Corpus> LoadCorpus()
    {
        const auto Json = loadJson("corpus.json").object();
        if (Json.isEmpty()) return std::nullopt;
        Corpus Result;
        for (const auto& Row : Json.value("documents").toArray()) Result.documents_.push_back(Row.toString());
        for (const auto& Item : Json.value("queries").toArray()) {
            const auto Row = Item.toObject();
            Result.queries_.push_back(Row.value("text").toString());
            auto& Expected = Result.expected_.emplace_back();
            for (const auto& Id : Row.value("hits").toArray()) Expected.push_back(Id.toInt());
        }
        return Result;
    }

    std::optional<QStringList> LoadQueries()
    {
        const auto Json = loadJson("queries.json").array();
        if (Json.isEmpty()) return std::nullopt;
        QStringList Result;
        for (const auto& Item : Json) Result.push_back(Item.toString());
        return Result;
    }

    QString OracleNormalize(QStringView Text)
    {
        static const QRegularExpression Space(QStringLiteral("[\\s]+"), QRegularExpression::UseUnicodePropertiesOption);
        auto Result = Text.toString().normalized(QString::NormalizationForm_C).toCaseFolded();
        return Result.replace(Space, QStringLiteral(" "));
    }

    Answers Oracle(const QStringList& Queries, const QStringList& Documents, ContentBoundary Boundary)
    {
        Scanner Scan(Queries, Boundary);
        for (qsizetype I = 0; I < Documents.size(); ++I) Scan.Add(quint32(I + 1), OracleNormalize(Documents[I]));
        return Scan.Take();
    }

    bool ReadPack(const QString& Directory, const Document& Visit)
    {
        const auto Files = QDir(Directory).entryInfoList({"*.bin"}, QDir::Files, QDir::Name);
        quint32 Id = 0;
        for (const auto& Info : Files) {
            QFile File(Info.absoluteFilePath());
            if (!File.open(QIODevice::ReadOnly)) return false;
            while (File.pos() < File.size()) {
                const auto Header = File.read(16);
                if (Header.size() != 16 || Id == UINT32_MAX) return false;
                const auto PathSize = qFromLittleEndian<quint32>(Header.constData());
                const auto FileSize = qFromLittleEndian<quint64>(Header.constData() + 4);
                const auto BodySize = qFromLittleEndian<quint32>(Header.constData() + 12);
                if (quint64(PathSize) + BodySize > quint64(File.size() - File.pos())) return false;
                const auto Path = File.read(PathSize);
                const auto Body = File.read(BodySize);
                if (Path.size() != PathSize || Body.size() != BodySize || !Body.isValidUtf8()
                    || !Visit(++Id, Path, FileSize, Body)) return false;
            }
        }
        return Id != 0;
    }

    bool ReadOrderedPack(const QString& Directory, const Document& Visit)
    {
        // 구축 순서는 연구와 같은 UTF-8 경로 순이다. 정답 비교의 문서 번호는 팩 순서를 유지한다.
        struct Reference
        {
            QByteArray name_;
            qint64 offset_;
            quint64 size_;
            quint32 bodyBytes_, part_, id_;
        };
        std::vector<Reference> Rows;
        std::vector<std::unique_ptr<QFile>> Parts;
        for (const auto& Info : QDir(Directory).entryInfoList({"*.bin"}, QDir::Files, QDir::Name)) {
            auto Part = std::make_unique<QFile>(Info.absoluteFilePath());
            if (!Part->open(QIODevice::ReadOnly)) return false;
            while (Part->pos() < Part->size()) {
                const auto Header = Part->read(16);
                if (Header.size() != 16 || Rows.size() >= UINT32_MAX) return false;
                const auto NameBytes = qFromLittleEndian<quint32>(Header.constData());
                const auto FileBytes = qFromLittleEndian<quint64>(Header.constData() + 4);
                const auto BodyBytes = qFromLittleEndian<quint32>(Header.constData() + 12);
                if (quint64(NameBytes) + BodyBytes > quint64(Part->size() - Part->pos())) return false;
                auto Name = Part->read(NameBytes);
                if (Name.size() != NameBytes) return false;
                const auto Offset = Part->pos();
                Rows.push_back({std::move(Name), Offset, FileBytes, BodyBytes, quint32(Parts.size()), quint32(Rows.size() + 1)});
                if (!Part->seek(Offset + BodyBytes)) return false;
            }
            Parts.push_back(std::move(Part));
        }
        std::stable_sort(Rows.begin(), Rows.end(), [](const Reference& A, const Reference& B) { return A.name_ < B.name_; });
        for (const auto& Row : Rows) {
            auto& Part = *Parts[Row.part_];
            if (!Part.seek(Row.offset_)) return false;
            const auto Body = Part.read(Row.bodyBytes_);
            if (Body.size() != Row.bodyBytes_ || !Body.isValidUtf8() || !Visit(Row.id_, Row.name_, Row.size_, Body)) return false;
        }
        return !Rows.empty();
    }

    std::optional<Answers> PackOracle(const QString& Directory, const QStringList& Queries, ContentBoundary Boundary)
    {
        Scanner Scan(Queries, Boundary);
        if (!ReadPack(Directory, [&](quint32 Id, QByteArrayView, quint64, QByteArrayView Body) {
            Scan.Add(Id, OracleNormalize(QString::fromUtf8(Body)));
            return true;
        })) return std::nullopt;
        return Scan.Take();
    }
}
