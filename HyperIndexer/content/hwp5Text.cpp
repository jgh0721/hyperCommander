#include "stdafx.h"
#include "legacyOffice.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtEndian>
// Qt 키트가 내보내는 zlib(Qt6::ZlibPrivate). UniqueLibs/document/hwpInputInspection.cpp와 같은 raw inflate.
#include <zlib.h>
#include <algorithm>
#include <array>
#include <memory>

namespace hc::index::content
{
    namespace
    {
        // HWP 5.0 문서 구조(한글과컴퓨터 공개 문서) 4.1, 4.2.
        constexpr quint32 HeaderCompressed = 0x01, HeaderPassword = 0x02, HeaderDistribution = 0x04, HeaderDrm = 0x10,
                          HeaderCertificateEncryption = 0x100, HeaderCertificateDrm = 0x400;
        constexpr quint32 TagParaText = 0x10 + 51;     // HWPTAG_BEGIN + 51
        // 문서 하나의 압축 해제 총량. 압축 폭탄을 시간 제한(5 s)보다 먼저 끊는다. 실제 문서의 본문 레코드는 원본의 수 배다.
        constexpr quint64 InflateBudget = 256ull << 20;
        constexpr int MaxSections = 1024;

        // 구역 스트림 하나를 레코드 단위로 읽는다. 압축 문서는 고정 64 KB 출력 버퍼로 흘려 풀어서, 스트림이 얼마나 크게
        // 풀리든 메모리는 늘지 않는다.
        class SectionStream
        {
        public:
            enum class Error : quint8 { None, Data, Truncated, Budget };

            SectionStream(QByteArrayView Data, bool Compressed, quint64& Budget)
                : data_(Data), compressed_(Compressed), budget_(Budget)
            {
                if (!compressed_) return;
                buffer_ = std::make_unique<char[]>(BufferSize);
                stream_.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data_.data()));
                stream_.avail_in = uInt(data_.size());
                if (inflateInit2(&stream_, -MAX_WBITS) == Z_OK) initialized_ = true;
                else error_ = Error::Data;
            }
            ~SectionStream()
            {
                if (initialized_) inflateEnd(&stream_);
            }
            SectionStream(const SectionStream&) = delete;
            SectionStream& operator=(const SectionStream&) = delete;

            Error Failure() const { return error_; }

            // 최대 Count바이트를 읽어 읽은 수를 돌려준다. 끝이나 오류면 Count보다 적다.
            qsizetype Read(char* Out, qsizetype Count)
            {
                qsizetype Done = 0;
                while (Done < Count) {
                    if (!compressed_) {
                        const auto Take = std::min<qsizetype>(Count - Done, data_.size() - at_);
                        if (Take <= 0) break;
                        if (Out) std::memcpy(Out + Done, data_.data() + at_, size_t(Take));
                        at_ += Take;
                        Done += Take;
                        continue;
                    }
                    if (at_ == length_ && !fill()) break;
                    const auto Take = std::min<qsizetype>(Count - Done, length_ - at_);
                    if (Out) std::memcpy(Out + Done, buffer_.get() + at_, size_t(Take));
                    at_ += Take;
                    Done += Take;
                }
                return Done;
            }

            bool Skip(quint64 Count)
            {
                while (Count) {
                    const auto Step = qsizetype(std::min<quint64>(Count, 1u << 30));
                    if (Read(nullptr, Step) != Step) return false;
                    Count -= quint64(Step);
                }
                return true;
            }

        private:
            static constexpr qsizetype BufferSize = 64 * 1024;

            bool fill()
            {
                for (;;) {
                    if (ended_ || error_ != Error::None || !initialized_) return false;
                    stream_.next_out = reinterpret_cast<Bytef*>(buffer_.get());
                    stream_.avail_out = uInt(BufferSize);
                    const auto Code = inflate(&stream_, Z_NO_FLUSH);
                    const auto Produced = BufferSize - qsizetype(stream_.avail_out);
                    if (Code == Z_STREAM_END) {
                        ended_ = true;
                    } else if (Code == Z_BUF_ERROR) {
                        // 더 나아갈 수 없다: 입력을 다 썼는데 스트림 끝 표식이 없는 잘린 deflate.
                        error_ = Error::Truncated;
                        return false;
                    } else if (Code != Z_OK) {
                        error_ = Error::Data;
                        return false;
                    }
                    if (quint64(Produced) > budget_) {
                        error_ = Error::Budget;
                        return false;
                    }
                    budget_ -= quint64(Produced);
                    at_ = 0;
                    length_ = Produced;
                    // 블록 머리만 읽고 출력이 없을 수 있다 — 끝이 아니면 다시 푼다.
                    if (Produced > 0) return true;
                }
            }

            QByteArrayView data_;
            bool compressed_ = false;
            quint64& budget_;
            z_stream stream_{};
            bool initialized_ = false, ended_ = false;
            Error error_ = Error::None;
            std::unique_ptr<char[]> buffer_;
            qsizetype at_ = 0, length_ = 0;
        };

        // HWPTAG_PARA_TEXT의 WCHAR 배열. 0x00–0x1F는 제어 문자다:
        // 문자형(1 WCHAR) 0·10·13·24–31, 인라인형·확장형(8 WCHAR: 제어 문자 + 정보 6 + 같은 제어 문자) 1–9·11·12·14–23.
        class ParaText
        {
        public:
            void Begin() { skip_ = 0; }
            void Put(char16_t Unit, TextSink& Sink)
            {
                if (skip_) {
                    --skip_;
                    return;
                }
                if (Unit >= 0x20) {
                    Sink.Append(Unit);
                    return;
                }
                switch (Unit) {
                case 10: case 13: Sink.LineBreak(); return;     // 한 줄 끝, 문단 끝
                case 24: Sink.Append(u'-'); return;             // 하이픈
                case 30: case 31: Sink.Append(u' '); return;    // 묶음 빈칸, 고정폭 빈칸
                case 0: case 25: case 26: case 27: case 28: case 29: return;
                case 9:                                         // 탭(인라인형)
                    Sink.Append(u'\t');
                    skip_ = 7;
                    return;
                default:                                        // 표·그림·각주·필드 등: 본문은 뒤따르는 하위 문단 레코드에 있다
                    skip_ = 7;
                    return;
                }
            }

        private:
            int skip_ = 0;
        };

        ExtractFailure StreamError(SectionStream::Error Error, TextSink& Sink, QString& Reason)
        {
            switch (Error) {
            case SectionStream::Error::Budget:
                Reason = QStringLiteral("hwp-inflate-budget");
                Sink.MarkTruncated();
                return ExtractFailure::None;
            case SectionStream::Error::Truncated:
                Reason = QStringLiteral("hwp-inflate-truncated");
                return ExtractFailure::Corrupt;
            case SectionStream::Error::Data:
                Reason = QStringLiteral("hwp-inflate-data");
                return ExtractFailure::Corrupt;
            default:
                Reason = QStringLiteral("hwp-record-range");
                return ExtractFailure::Corrupt;
            }
        }
    }

    ExtractFailure ExtractHwp5Text(const CompoundFile& File, TextSink& Sink, QString& Reason)
    {
        QByteArray Header;
        // FileHeader는 정확히 256바이트: 서명 32, 버전 4, 속성 4, …
        if (File.ReadStream(u"FileHeader", 256, Header) != CompoundFile::Read::Ok || Header.size() != 256
            || !Header.startsWith("HWP Document File")) {
            Reason = QStringLiteral("hwp-file-header");
            return ExtractFailure::Corrupt;
        }
        if ((qFromLittleEndian<quint32>(Header.constData() + 32) >> 24) != 5) {
            Reason = QStringLiteral("hwp-version");
            return ExtractFailure::Unsupported;
        }
        const auto Flags = qFromLittleEndian<quint32>(Header.constData() + 36);
        if (Flags & (HeaderPassword | HeaderCertificateEncryption)) {
            Reason = QStringLiteral("hwp-password");
            return ExtractFailure::Encrypted;
        }
        if (Flags & (HeaderDrm | HeaderCertificateDrm)) {
            Reason = QStringLiteral("hwp-drm");
            return ExtractFailure::Encrypted;
        }
        // 배포용 문서는 본문이 BodyText가 아니라 암호화된 ViewText에 있다.
        if (Flags & HeaderDistribution) {
            Reason = QStringLiteral("hwp-distribution");
            return ExtractFailure::Encrypted;
        }
        const bool Compressed = (Flags & HeaderCompressed) != 0;
        quint64 Budget = InflateBudget;
        ParaText Text;
        QByteArray Section;
        std::array<char, 8192> Chunk;
        int Sections = 0;
        for (; Sections < MaxSections && !Sink.Full(); ++Sections) {
            const auto Result = File.ReadStream(QStringLiteral("BodyText/Section%1").arg(Sections), MaxExtractInput, Section);
            if (Result == CompoundFile::Read::Missing) break;
            if (Result != CompoundFile::Read::Ok) {
                Reason = Result == CompoundFile::Read::TooLarge ? QStringLiteral("hwp-section-size") : QStringLiteral("hwp-section-read");
                return ExtractFailure::Corrupt;
            }
            SectionStream Stream(Section, Compressed, Budget);
            while (!Sink.Full()) {
                char Head[4];
                const auto Got = Stream.Read(Head, 4);
                if (Got == 0 && Stream.Failure() == SectionStream::Error::None) break;
                if (Got != 4) return StreamError(Stream.Failure(), Sink, Reason);
                const auto Value = qFromLittleEndian<quint32>(Head);
                const auto Tag = Value & 0x3FF;
                quint64 Size = Value >> 20;
                // 크기 0xFFF는 뒤따르는 32비트 확장 크기.
                if (Size == 0xFFF) {
                    if (Stream.Read(Head, 4) != 4) return StreamError(Stream.Failure(), Sink, Reason);
                    Size = qFromLittleEndian<quint32>(Head);
                }
                if (Tag != TagParaText) {
                    if (!Stream.Skip(Size)) return StreamError(Stream.Failure(), Sink, Reason);
                    continue;
                }
                Text.Begin();
                quint64 Left = Size;
                while (Left >= 2 && !Sink.Full()) {
                    const auto Want = qsizetype(std::min<quint64>(Left & ~quint64(1), Chunk.size()));
                    if (Stream.Read(Chunk.data(), Want) != Want) return StreamError(Stream.Failure(), Sink, Reason);
                    Left -= quint64(Want);
                    for (qsizetype I = 0; I < Want && !Sink.Full(); I += 2) Text.Put(qFromLittleEndian<quint16>(Chunk.data() + I), Sink);
                }
                if (Sink.Full()) break;
                if (Left && !Stream.Skip(Left)) return StreamError(Stream.Failure(), Sink, Reason);
            }
            if (Stream.Failure() == SectionStream::Error::Budget) return StreamError(Stream.Failure(), Sink, Reason);
        }
        if (Sections == 0) {
            Reason = QStringLiteral("hwp-no-body");
            return ExtractFailure::Corrupt;
        }
        return ExtractFailure::None;
    }
}
