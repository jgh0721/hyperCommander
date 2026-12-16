#include "stdafx.h"
#include "contentSegmentMerge.hpp"

/// 모듈
#include "postingCodec.hpp"
#include "propsStore.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QTemporaryFile>
#include <QtEndian>
#include <algorithm>
#include <queue>

namespace hc::index::content
{
    namespace
    {
        constexpr auto Removed = UINT32_MAX;

        template<typename T>
        bool writeRow(QIODevice& File, const T& Row)
        {
            return File.write(reinterpret_cast<const char*>(&Row), sizeof(Row)) == sizeof(Row);
        }

        bool write(QIODevice& File, QByteArrayView Data)
        {
            return Data.empty() || File.write(Data.data(), Data.size()) == Data.size();
        }

        bool stopped(const std::atomic_bool* Cancel) { return Cancel && Cancel->load(std::memory_order_relaxed); }

        struct MergeInput
        {
            explicit MergeInput(std::shared_ptr<ContentSegmentReader> Reader)
                : reader_(std::move(Reader)), stream_(*reader_) {}
            std::shared_ptr<ContentSegmentReader> reader_;
            ContentSegmentReader::Stream stream_;
            std::vector<DocumentId> docMap_;
            ContentSegmentReader::TermCursor cursor_;
            std::optional<ContentSegmentReader::Term> term_;
        };

        class PositionSink
        {
        public:
            explicit PositionSink(QIODevice& Output) : output_(Output) { buffer_.reserve(BufferBytes); }
            uint64_t Offset() const { return uint64_t(output_.pos() + buffer_.size()); }
            bool Append(QByteArrayView Row)
            {
                if (rows_ && rows_ % format::PostingSkipInterval == 0) {
                    const auto Skip = qToLittleEndian(bytes_);
                    skips_.append(reinterpret_cast<const char*>(&Skip), sizeof(Skip));
                }
                ++rows_;
                bytes_ += Row.size();
                return append(Row);
            }

            std::optional<uint64_t> FinishTerm()
            {
                const auto Size = bytes_ + skips_.size();
                if (!append(skips_)) return std::nullopt;
                skips_.resize(0);
                bytes_ = 0;
                rows_ = 0;
                return Size;
            }

            bool Flush()
            {
                if (!write(output_, buffer_)) return false;
                buffer_.resize(0);
                return true;
            }
        private:
            bool append(QByteArrayView Bytes)
            {
                if (Bytes.size() >= BufferBytes) return Flush() && write(output_, Bytes);
                if (buffer_.size() + Bytes.size() > BufferBytes && !Flush()) return false;
                buffer_.append(Bytes);
                return true;
            }

            static constexpr qsizetype BufferBytes = 256 * 1024;
            QIODevice& output_;
            QByteArray buffer_, skips_;
            uint64_t bytes_ = 0;
            uint32_t rows_ = 0;
        };

        class Merger
        {
        public:
            Merger(const QString& Work, std::span<const std::shared_ptr<ContentSegmentReader>> Inputs,
                const std::function<bool(ContentId)>& Keep, const std::atomic_bool* Cancel)
                : positions_(Work + ".fold-pos-XXXXXX"), docs_(Work + ".fold-docs-XXXXXX"),
                blocks_(Work + ".fold-blocks-XXXXXX"), keep_(Keep), cancel_(Cancel)
            {
                inputs_.reserve(Inputs.size());
                for (const auto& Index : Inputs) inputs_.emplace_back(Index);
            }

            bool Write(QIODevice& Output, qsizetype Alignment, std::span<const SegmentStreamSection> Extra, bool Base)
            {
                if (!positions_.open() || !docs_.open() || !blocks_.open()) return false;
                std::vector<QByteArrayView> Properties;
                for (const auto& Input : inputs_) {
                    const auto Bytes = Input.reader_->Section("props");
                    if (!Bytes.empty()) Properties.push_back(Bytes);
                }
                std::vector<SegmentStreamSection> Sections{
                    {"body", nullptr, [&](QIODevice& Sink) { return body(Sink); }}, {"blocks", &blocks_}, {"docs", &docs_},
                    {"pm", nullptr, [&](QIODevice& Sink) { return postings(Sink); }},
                    {"dict", nullptr, [&](QIODevice& Sink) { return dictionary(Sink); }},
                    {"cpos", &positions_},
                    {"meta", nullptr, [&](QIODevice& Sink) {
                        return writeRow(Sink, format::SegmentMeta{Properties.empty() ? format::Version : props::SegmentVersion,
                            format::TokenizerVersion, documents_, 0, postings_});
                    }}
                };
                if (!Properties.empty()) Sections.push_back({"props", nullptr, [&](QIODevice& Sink) {
                    return props::Merge(Sink, Properties, Base, cancel_);
                }});
                Sections.insert(Sections.end(), Extra.begin(), Extra.end());
                return WriteSegmentImage(Output, Sections, Alignment) && !stopped(cancel_);
            }
        private:
            bool body(QIODevice& Sink)
            {
                BodyWriter Writer(docs_, blocks_, Sink);
                for (auto& Input : inputs_) {
                    const auto& Index = *Input.reader_;
                    if (!Index.VerifySections()) return false;
                    Input.docMap_.assign(Index.DocumentCount(), Removed);
                    BodyStore::Cache Cache;
                    for (DocumentId Doc = 0; Doc < Index.DocumentCount(); ++Doc) {
                        if (stopped(cancel_)) return false;
                        const auto Content = Index.ContentOf(Doc);
                        if (!Content) return false;
                        if (!keep_(*Content)) continue;
                        const auto Body = Input.stream_.ReadBody(Doc, Cache);
                        if (!Body || documents_ == Removed || !Writer.Add(*Content, Body->toUtf8())) return false;
                        Input.docMap_[Doc] = documents_++;
                    }
                    Input.stream_.ReleaseBody();
                }
                return Writer.Finish() && docs_.flush() && blocks_.flush();
            }

            bool postings(QIODevice& Sink)
            {
                using Head = std::pair<Gram, size_t>;
                std::priority_queue<Head, std::vector<Head>, std::greater<>> Heads;
                for (size_t I = 0; I < inputs_.size(); ++I) {
                    auto& Input = inputs_[I];
                    if (!Input.stream_.NextTerm(Input.cursor_, Input.term_)) return false;
                    if (Input.term_) Heads.push({Input.term_->key_, I});
                }

                Gram Previous = 0;
                Postings List, Decoded;
                PositionSink Positions(positions_);
                while (!Heads.empty()) {
                    if (stopped(cancel_)) return false;
                    const auto Key = Heads.top().first;
                    const auto PositionOffset = Positions.Offset();
                    while (!Heads.empty() && Heads.top().first == Key) {
                        auto& Input = inputs_[Heads.top().second];
                        const auto I = Heads.top().second;
                        Heads.pop();
                        if (!Input.stream_.ReadPostings(*Input.term_, Decoded)) return false;
                        if (Input.term_->posBytes_ && !Input.stream_.VisitPositionRows(*Input.term_, [&](uint32_t Ordinal, QByteArrayView Row) {
                            return Input.docMap_[Decoded[Ordinal].document_] == Removed || Positions.Append(Row);
                        })) return false;
                        for (auto Row : Decoded) {
                            const auto Id = Input.docMap_[Row.document_];
                            if (Id == Removed) continue;
                            List.push_back({Id, Row.mask_});
                        }
                        if (!Input.stream_.NextTerm(Input.cursor_, Input.term_)) return false;
                        if (Input.term_) Heads.push({Input.term_->key_, I});
                    }
                    if (List.empty()) continue;
                    const auto Encoded = EncodePostings(List, documents_);
                    if (!Encoded || keys_ == UINT32_MAX) return false;
                    if (keys_ % format::DictionaryGroupKeys == 0) {
                        groups_.push_back({Key, uint64_t(dictionary_.size()), uint64_t(Sink.pos()), PositionOffset});
                        Previous = Key;
                    }
                    const auto Cpos = Positions.FinishTerm();
                    if (!Cpos) return false;
                    AppendVarint(dictionary_, Key - Previous);
                    AppendVarint(dictionary_, (uint64_t(List.size()) << 1) | Encoded->bitmap_);
                    AppendVarint(dictionary_, Encoded->bytes_.size());
                    AppendVarint(dictionary_, *Cpos);
                    if (!write(Sink, Encoded->bytes_)) return false;
                    ++keys_;
                    postings_ += List.size();
                    Previous = Key;
                    List.clear();
                }
                return Positions.Flush() && positions_.flush();
            }

            bool dictionary(QIODevice& Sink) const
            {
                return writeRow(Sink, format::DictionaryHeader{uint32_t(groups_.size()), keys_})
                    && write(Sink, QByteArrayView(reinterpret_cast<const char*>(groups_.data()), groups_.size() * sizeof(groups_[0])))
                    && write(Sink, dictionary_);
            }

            QTemporaryFile positions_, docs_, blocks_;
            std::vector<MergeInput> inputs_;
            const std::function<bool(ContentId)>& keep_;
            const std::atomic_bool* cancel_;
            std::vector<format::DictionaryGroup> groups_;
            QByteArray dictionary_;
            DocumentId documents_ = 0;
            uint32_t keys_ = 0;
            uint64_t postings_ = 0;
        };
    }

    bool MergeContentSegments(QIODevice& Output, qsizetype Alignment, const QString& WorkDirectory,
        std::span<const std::shared_ptr<ContentSegmentReader>> Inputs, const std::function<bool(ContentId)>& Keep,
        std::span<const SegmentStreamSection> Extra, const std::atomic_bool* Cancel, bool Base)
    {
        return Merger(WorkDirectory, Inputs, Keep, Cancel).Write(Output, Alignment, Extra, Base);
    }
}
