#include "HyperIndexer/stdafx.h"
#include "tstContentExtract.hpp"

/// 모듈
#include "HyperIndexer/content/contentSniff.hpp"
#include "HyperIndexer/content/localFile.hpp"
#include "HyperIndexer/content/mediaCandidates.hpp"
#include "HyperIndexer/content/extract.hpp"
#include "HyperIndexer/content/extractWorker.hpp"
#include "HyperIndexer/content/tagRangeSource.hpp"
#include <tlhelp32.h>

/// 공통 라이브러리
#include "commonLibs/document/epub/epubArchive.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtEndian>
#include <QtCore/qt_windows.h>
#include <objbase.h>
#include <zlib.h>
#include <algorithm>
#include <future>
#include <map>
#include <thread>
#include <vector>

namespace hc::index::tests
{
    namespace
    {
        using namespace hc::index::content;

        void Put16(QByteArray& Bytes, qsizetype At, quint16 Value) { qToLittleEndian(Value, Bytes.data() + At); }
        void Put32(QByteArray& Bytes, qsizetype At, quint32 Value) { qToLittleEndian(Value, Bytes.data() + At); }
        quint16 Get16(const QByteArray& Bytes, qsizetype At) { return qFromLittleEndian<quint16>(Bytes.constData() + At); }
        quint32 Get32(const QByteArray& Bytes, qsizetype At) { return qFromLittleEndian<quint32>(Bytes.constData() + At); }
        void Add16(QByteArray& Bytes, quint16 Value)
        {
            char Data[2];
            qToLittleEndian(Value, Data);
            Bytes.append(Data, 2);
        }
        void Add32(QByteArray& Bytes, quint32 Value)
        {
            char Data[4];
            qToLittleEndian(Value, Data);
            Bytes.append(Data, 4);
        }
        QByteArray Utf16(QStringView Text)
        {
            QByteArray Result;
            for (const auto Unit : Text) Add16(Result, Unit.unicode());
            return Result;
        }
        QString Ctl(char16_t Unit) { return QString(QChar(Unit)); }

        // 메모리 위 CFB를 구조적 저장소(StgCreateDocfileOnILockBytes)로 만든다. 이 파일의 시험 문서는 모두 여기서 만든
        // 직접 작성한 문장이고, 저장소에 바이너리 픽스처를 두지 않는다.
        class CfbBuilder
        {
        public:
            CfbBuilder()
            {
                if (FAILED(CreateILockBytesOnHGlobal(nullptr, TRUE, &lock_))) return;
                if (FAILED(StgCreateDocfileOnILockBytes(lock_, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &root_))) root_ = nullptr;
            }
            ~CfbBuilder()
            {
                for (auto& Item : storages_) Item.second->Release();
                if (root_) root_->Release();
                if (lock_) lock_->Release();
            }
            bool Add(const QString& Path, const QByteArray& Data)
            {
                if (!root_) return false;
                const auto Parts = Path.split(u'/');
                IStorage* Parent = root_;
                QString Key;
                for (qsizetype I = 0; I + 1 < Parts.size(); ++I) {
                    Key += Parts[I] + u'/';
                    auto It = storages_.find(Key);
                    if (It == storages_.end()) {
                        IStorage* Child = nullptr;
                        if (FAILED(Parent->CreateStorage(reinterpret_cast<const wchar_t*>(Parts[I].utf16()), STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &Child)))
                            return false;
                        It = storages_.emplace(Key, Child).first;
                    }
                    Parent = It->second;
                }
                IStream* Stream = nullptr;
                if (FAILED(Parent->CreateStream(reinterpret_cast<const wchar_t*>(Parts.back().utf16()), STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &Stream)))
                    return false;
                ULONG Written = 0;
                const HRESULT Hr = Data.isEmpty() ? S_OK : Stream->Write(Data.constData(), ULONG(Data.size()), &Written);
                Stream->Release();
                return SUCCEEDED(Hr) && Written == ULONG(Data.size());
            }
            QByteArray Finish()
            {
                for (auto& Item : storages_) {
                    Item.second->Commit(STGC_DEFAULT);
                    Item.second->Release();
                }
                storages_.clear();
                if (!root_ || FAILED(root_->Commit(STGC_DEFAULT))) return {};
                root_->Release();
                root_ = nullptr;
                STATSTG Info{};
                HGLOBAL Memory = nullptr;
                if (FAILED(lock_->Stat(&Info, STATFLAG_NONAME)) || FAILED(GetHGlobalFromILockBytes(lock_, &Memory))) return {};
                const auto* Data = static_cast<const char*>(GlobalLock(Memory));
                QByteArray Result(Data, qsizetype(Info.cbSize.QuadPart));
                GlobalUnlock(Memory);
                return Result;
            }

        private:
            ILockBytes* lock_ = nullptr;
            IStorage* root_ = nullptr;
            std::map<QString, IStorage*> storages_;
        };

        // CFB v3(512바이트 섹터) 안의 디렉터리 항목 위치. 손상 시험에서 FAT·길이를 고칠 때 쓴다.
        quint32 FatSlot(const QByteArray& Bytes, quint32 Sector)
        {
            const auto FatSector = Get32(Bytes, 0x4C + 4 * (Sector / 128));
            return (FatSector + 1) * 512 + 4 * (Sector % 128);
        }
        qsizetype FindEntry(const QByteArray& Bytes, QStringView Name)
        {
            quint32 Sector = Get32(Bytes, 0x30);
            for (int Guard = 0; Sector < 0xFFFFFFFAu && Guard < 64; ++Guard) {
                for (int Entry = 0; Entry < 4; ++Entry) {
                    const qsizetype At = (qsizetype(Sector) + 1) * 512 + Entry * 128;
                    if (At + 128 > Bytes.size()) return -1;
                    const auto Length = Get16(Bytes, At + 0x40);
                    if (Length >= 2 && Length <= 64
                        && QStringView(reinterpret_cast<const char16_t*>(Bytes.constData() + At), Length / 2 - 1) == Name) return At;
                }
                Sector = Get32(Bytes, FatSlot(Bytes, Sector));
            }
            return -1;
        }

        // Word 97 .doc: FIB(nFib 0x00C1, 1Table) + 조각 2개(CP1252 압축, UTF-16) + Prc 하나를 앞에 둔 CLX.
        // WordDocument는 PadTo까지 채워 4 KB 이상이면 미니 스트림이 아닌 일반 섹터에 놓인다.
        QByteArray MakeDoc(const QByteArray& Ansi, const QString& Unicode, quint16 ExtraFlags = 0, qsizetype PadTo = 8192)
        {
            QByteArray Word(0x600, '\0');
            Put16(Word, 0x00, 0xA5EC);
            Put16(Word, 0x02, 0x00C1);
            Put16(Word, 0x0A, quint16(0x0200 | ExtraFlags));  // fWhichTblStm = 1Table
            Put16(Word, 0x20, 14);                              // csw
            Put16(Word, 0x3E, 22);                              // cslw
            Put32(Word, 0x40 + 12, quint32(Ansi.size() + Unicode.size()));   // ccpText
            Put16(Word, 0x98, 0x5D);                            // cbRgFcLcb
            const qsizetype AnsiAt = Word.size();
            Word += Ansi;
            if (Word.size() % 2) Word += '\0';
            const qsizetype UnicodeAt = Word.size();
            Word += Utf16(Unicode);
            if (Word.size() < PadTo) Word.resize(PadTo, '\0');
            QByteArray Table;
            Table += '\x01';                                    // Prc: grpprl 2바이트
            Add16(Table, 2);
            Table += QByteArray(2, '\0');
            Table += '\x02';                                    // Pcdt
            Add32(Table, 4 * 3 + 8 * 2);
            Add32(Table, 0);
            Add32(Table, quint32(Ansi.size()));
            Add32(Table, quint32(Ansi.size() + Unicode.size()));
            Add16(Table, 0);
            Add32(Table, quint32(AnsiAt * 2) | 0x40000000u);   // fCompressed: 바이트 위치 = fc / 2
            Add16(Table, 0);
            Add16(Table, 0);
            Add32(Table, quint32(UnicodeAt));
            Add16(Table, 0);
            Put32(Word, 0x1A2, 0);                              // fcClx
            Put32(Word, 0x1A6, quint32(Table.size()));          // lcbClx
            CfbBuilder Cfb;
            if (!Cfb.Add("WordDocument", Word) || !Cfb.Add("1Table", Table)) return {};
            return Cfb.Finish();
        }

        void Record(QByteArray& Stream, quint16 Type, const QByteArray& Data)
        {
            Add16(Stream, Type);
            Add16(Stream, quint16(Data.size()));
            Stream += Data;
        }
        QByteArray Bof(quint16 Kind)
        {
            QByteArray Data;
            Add16(Data, 0x0600);
            Add16(Data, Kind);
            Add16(Data, 0x0DBB);
            Add16(Data, 0x07CC);
            Add32(Data, 0);
            Add32(Data, 0x0006);
            return Data;
        }
        QByteArray BoundSheet(quint32 Position, const QString& Name)
        {
            QByteArray Data;
            Add32(Data, Position);
            Data += '\0';
            Data += '\0';
            Data += char(Name.size());
            Data += '\x01';
            Data += Utf16(Name);
            return Data;
        }
        QByteArray LabelSst(quint16 Row, quint32 Index)
        {
            QByteArray Data;
            Add16(Data, Row);
            Add16(Data, 0);
            Add16(Data, 15);
            Add32(Data, Index);
            return Data;
        }
        QByteArray Label(quint16 Row, const QString& Text)
        {
            QByteArray Data;
            Add16(Data, Row);
            Add16(Data, 0);
            Add16(Data, 15);
            Add16(Data, quint16(Text.size()));
            Data += '\x01';
            Data += Utf16(Text);
            return Data;
        }

        const QString XlsShared0 = QStringLiteral("공유 문자열");
        const QString XlsHead = QStringLiteral("Compressed head part");   // 20자, SST 안에서 8비트
        const QString XlsTail = QStringLiteral(" 후반부는 넓은 글자");      // CONTINUE에서 16비트로 바뀐다
        const QString XlsShared2 = QStringLiteral("끝 문자열");

        // BIFF8 Workbook: 시트 2개, SST 3개(두 번째 문자열이 SST/CONTINUE 경계에서 압축 → 비압축으로 바뀐다).
        QByteArray MakeXls(bool Encrypted = false, bool BrokenLength = false)
        {
            QByteArray Sst, Continue;
            Add32(Sst, 4);
            Add32(Sst, 3);
            Add16(Sst, quint16(XlsShared0.size()));
            Sst += '\x01';
            Sst += Utf16(XlsShared0);
            Add16(Sst, quint16(XlsHead.size() + XlsTail.size()));
            Sst += '\0';
            Sst += XlsHead.toLatin1();
            Continue += '\x01';                                  // 이어지는 글자는 16비트
            Continue += Utf16(XlsTail);
            Add16(Continue, quint16(XlsShared2.size()));         // 새 문자열 머리: 플래그 바이트 없음
            Continue += '\x01';
            Continue += Utf16(XlsShared2);
            QByteArray Sheet1, Sheet2;
            Record(Sheet1, 0x0809, Bof(0x0010));
            Record(Sheet1, 0x00FD, LabelSst(0, 1));
            Record(Sheet1, 0x0204, Label(1, QStringLiteral("인라인 라벨")));
            Record(Sheet1, 0x00FD, LabelSst(2, 0));
            Record(Sheet1, 0x00FD, LabelSst(3, 1));              // 같은 공유 문자열은 한 번만 낸다
            Record(Sheet1, 0x000A, {});
            Record(Sheet2, 0x0809, Bof(0x0010));
            Record(Sheet2, 0x00FD, LabelSst(0, 2));
            Record(Sheet2, 0x000A, {});
            const auto Globals = [&](quint32 First, quint32 Second) {
                QByteArray Stream;
                Record(Stream, 0x0809, Bof(0x0005));
                if (BrokenLength) {
                    Add16(Stream, 0x0204);
                    Add16(Stream, 0xFFF0);                       // 스트림을 넘는 길이
                    Stream += QByteArray(6, '\0');
                }
                if (Encrypted) Record(Stream, 0x002F, QByteArray(6, '\0'));
                Record(Stream, 0x0085, BoundSheet(First, QStringLiteral("첫 시트")));
                Record(Stream, 0x0085, BoundSheet(Second, QStringLiteral("Second")));
                Record(Stream, 0x00FC, Sst);
                Record(Stream, 0x003C, Continue);
                Record(Stream, 0x000A, {});
                return Stream;
            };
            const auto Size = Globals(0, 0).size();
            QByteArray Book = Globals(quint32(Size), quint32(Size + Sheet1.size())) + Sheet1 + Sheet2;
            if (BrokenLength) Book = Globals(0, 0);
            CfbBuilder Cfb;
            if (!Cfb.Add("Workbook", Book)) return {};
            return Cfb.Finish();
        }
        QString XlsExpected()
        {
            return QStringLiteral("첫 시트\n") + XlsHead + XlsTail + QStringLiteral("\n인라인 라벨\n") + XlsShared0 + QStringLiteral("\nSecond\n") + XlsShared2;
        }

        QByteArray Atom(quint16 VersionInstance, quint16 Type, const QByteArray& Data)
        {
            QByteArray Result;
            Add16(Result, VersionInstance);
            Add16(Result, Type);
            Add32(Result, quint32(Data.size()));
            return Result + Data;
        }
        QByteArray Container(quint16 Type, const QByteArray& Children) { return Atom(0x000F, Type, Children); }

        // PowerPoint 97: DocumentContainer > SlideListWithText > TextCharsAtom·TextBytesAtom, 그리고 건너뛸 MainMaster.
        QByteArray MakePpt(bool Encrypted = false, bool Broken = false)
        {
            const auto Slides = Atom(0, 0x0F9F, QByteArray(4, '\0')) + Atom(0, 0x0FA0, Utf16(QStringLiteral("제목 슬라이드\r둘째 줄")))
                + Atom(0, 0x0F9F, QByteArray(4, '\0')) + Atom(0, 0x0FA8, QByteArray("Body bytes \xe9t\xe9"));
            auto Document = Container(0x03E8, Container(0x0FF0, Slides)) + Container(0x03F8, Atom(0, 0x0FA0, Utf16(QStringLiteral("마스터 자리표시"))));
            if (Broken) Put32(Document, 4, 0x7FFFFFF0);
            QByteArray User;
            Add32(User, 0x14);
            Add32(User, Encrypted ? 0xF3D1C4DFu : 0xE391C05Fu);
            Add32(User, 0);
            Add16(User, 0);
            Add16(User, 0x03F4);
            User += '\x03';
            User += '\0';
            Add16(User, 0);
            CfbBuilder Cfb;
            if (!Cfb.Add("PowerPoint Document", Document) || !Cfb.Add("Current User", Atom(0, 0x0FF6, User))) return {};
            return Cfb.Finish();
        }
        const QString PptExpected = QStringLiteral("제목 슬라이드\n둘째 줄\nBody bytes été");

        QByteArray HwpRecord(quint32 Tag, quint32 Level, const QByteArray& Data)
        {
            QByteArray Result;
            if (Data.size() < 0xFFF) {
                Add32(Result, Tag | (Level << 10) | (quint32(Data.size()) << 20));
            } else {
                Add32(Result, Tag | (Level << 10) | (0xFFFu << 20));   // 확장 크기
                Add32(Result, quint32(Data.size()));
            }
            return Result + Data;
        }
        // 인라인·확장 제어 문자: 코드 + 정보 6 WCHAR + 같은 코드 = 8 WCHAR.
        QByteArray HwpControl(quint16 Code)
        {
            QByteArray Result;
            Add16(Result, Code);
            for (int I = 0; I < 6; ++I) Add16(Result, 0x4141);
            Add16(Result, Code);
            return Result;
        }
        QByteArray HwpChar(quint16 Code)
        {
            QByteArray Result;
            Add16(Result, Code);
            return Result;
        }
        QByteArray RawDeflate(const QByteArray& Data)
        {
            z_stream Stream{};
            if (deflateInit2(&Stream, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
            QByteArray Result(qsizetype(deflateBound(&Stream, uLong(Data.size()))), '\0');
            Stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(Data.constData()));
            Stream.avail_in = uInt(Data.size());
            Stream.next_out = reinterpret_cast<Bytef*>(Result.data());
            Stream.avail_out = uInt(Result.size());
            const bool Ok = deflate(&Stream, Z_FINISH) == Z_STREAM_END;
            Result.resize(qsizetype(Stream.total_out));
            deflateEnd(&Stream);
            return Ok ? Result : QByteArray();
        }
        QString HwpBig(int Repeat) { return QStringLiteral("가나다라마바사아자차카타파하").repeated(Repeat); }

        // 한글 5.0: FileHeader(256 B) + BodyText/Section0·1. Flags 0x01이면 구역을 raw deflate로 압축한다.
        QByteArray MakeHwp(quint32 Flags, int Repeat = 200, bool TruncateDeflate = false, bool BrokenRecord = false)
        {
            QByteArray Header(256, '\0');
            std::memcpy(Header.data(), "HWP Document File", 17);
            Put32(Header, 32, 0x05000300);
            Put32(Header, 36, Flags);
            QByteArray First;
            First += HwpRecord(66, 0, QByteArray(22, '\0'));                          // PARA_HEADER
            First += HwpRecord(67, 1, Utf16(u"본문 ") + HwpControl(9) + Utf16(u"탭 뒤") + HwpControl(11) + Utf16(u"표 앞") + HwpChar(13));
            First += HwpRecord(68, 1, QByteArray(8, '\x01'));                         // PARA_CHAR_SHAPE (건너뜀)
            First += HwpRecord(66, 0, QByteArray(22, '\0'));
            First += HwpRecord(67, 1, Utf16(HwpBig(Repeat)) + HwpChar(13));           // 0xFFF바이트 이상이면 확장 크기
            if (BrokenRecord) Add32(First, 67 | (1u << 10) | (0x200u << 20));        // 512바이트라고 했지만 끝
            QByteArray Second = HwpRecord(67, 0, Utf16(u"둘째 구역") + HwpChar(24) + Utf16(u"하이픈") + HwpChar(30) + Utf16(u"끝") + HwpChar(13));
            if (Flags & 0x01) {
                First = RawDeflate(First);
                Second = RawDeflate(Second);
                if (First.isEmpty() || Second.isEmpty()) return {};
            }
            if (TruncateDeflate) First.truncate(First.size() / 2);
            CfbBuilder Cfb;
            if (!Cfb.Add("FileHeader", Header) || !Cfb.Add("BodyText/Section0", First) || !Cfb.Add("BodyText/Section1", Second)) return {};
            return Cfb.Finish();
        }
        QString HwpExpected(int Repeat = 200)
        {
            return QStringLiteral("본문 \t탭 뒤표 앞\n") + HwpBig(Repeat) + QStringLiteral("\n둘째 구역-하이픈 끝");
        }

        const QByteArray DocAnsi("Plain caf\xe9 \x93quoted\x94\r");
        QString DocUnicode()
        {
            return QStringLiteral("한글 문단\r필드: ") + Ctl(0x13) + QStringLiteral(" HYPERLINK \"http://example.invalid\" ") + Ctl(0x14)
                + QStringLiteral("링크 결과") + Ctl(0x15) + QStringLiteral(" 끝\r표 칸") + Ctl(0x07) + QStringLiteral("다음 칸") + Ctl(0x07) + u'\r';
        }
        const QString DocExpected = QStringLiteral("Plain café “quoted”\n한글 문단\n필드: 링크 결과 끝\n표 칸\t다음 칸");

        QByteArray MakeXlsx(const QString& Shared)
        {
            document::epub::detail::StoredZipWriter Zip({});
            Zip.Add("xl/sharedStrings.xml", (QStringLiteral("<?xml version='1.0' encoding='UTF-8'?><sst xmlns='http://schemas.openxmlformats.org/spreadsheetml/2006/main'><si><t>")
                + Shared + QStringLiteral("</t></si></sst>")).toUtf8());
            Zip.Add("xl/worksheets/sheet1.xml", QByteArrayLiteral("<worksheet><sheetData><row><c t='inlineStr'><is><t>inline cell</t></is></c></row></sheetData></worksheet>"));
            return Zip.Finish();
        }

        // 워드패드식 RTF를 .doc 이름으로 저장한 것: 글꼴표 \fcharset129(CP949) 바이트, \uN 대체 글자, 필드 결과, 그림·책갈피 건너뛰기.
        const QByteArray RtfDoc(
            "{\\rtf1\\ansi\\ansicpg1252\\deff0{\\fonttbl{\\f0\\fswiss\\fcharset0 Arial;}{\\f1\\fnil\\fcharset129 \\'b1\\'bc\\'b8\\'b2;}}\r\n"
            "{\\colortbl;\\red0\\green0\\blue0;}\r\n{\\*\\generator Riched20 10.0;}\\viewkind4\\uc1\\pard\\f0\\fs20 Hello \\b bold\\b0  world\\par\r\n"
            "\\f1\\'c7\\'d1\\'b1\\'db \\f0 and \\u54620?\\u44544? unicode\\par\r\n"
            "{\\field{\\*\\fldinst HYPERLINK \"http://example.invalid\"}{\\fldrslt link text}}\\tab tabbed\\par\r\n"
            "{\\pict\\wmetafile8 0102abcdef}{\\*\\bkmkstart b}end\\'e9\\par}");
        const QString RtfExpected = QStringLiteral("Hello bold world\n한글 and 한글 unicode\nlink text\ttabbed\nendé");

        // Word 6.0(wIdent 0xA5DC, nFib 0x0065): fcMin..fcMac의 8비트 글자, 언어 ID 0x0412 → CP949.
        QByteArray MakeWord6(const QString& Text)
        {
            const auto Wide = Text.toStdWString();
            const int Need = WideCharToMultiByte(949, 0, Wide.data(), int(Wide.size()), nullptr, 0, nullptr, nullptr);
            QByteArray Bytes(Need, '\0');
            WideCharToMultiByte(949, 0, Wide.data(), int(Wide.size()), Bytes.data(), Need, nullptr, nullptr);
            QByteArray Word(0x300, '\0');
            Put16(Word, 0x00, 0xA5DC);
            Put16(Word, 0x02, 0x0065);
            Put16(Word, 0x06, 0x0412);
            Put32(Word, 0x18, 0x300);
            Put32(Word, 0x1C, quint32(0x300 + Bytes.size()));
            Put32(Word, 0x34, quint32(Bytes.size()));
            Word += Bytes;
            CfbBuilder Cfb;
            if (!Cfb.Add("WordDocument", Word)) return {};
            return Cfb.Finish();
        }

        QString Describe(const ExtractOutcome& Result)
        {
            return QStringLiteral("status=%1 failure=%2 reason=%3 chars=%4").arg(int(Result.status_)).arg(FailureName(Result.failure_))
                .arg(Result.reason_).arg(Result.text_.size());
        }
    }

    void ContentSniff()
    {
        QVERIFY(IsDeniedExtension(u"C:/data/image.PNG"));
        QVERIFY(IsDeniedExtension(u"lib\\libfoo.a"));
        QVERIFY(IsDeniedExtension(u"png"));
        QVERIFY(IsDeniedExtension(u"archive.tar.gz"));
        QVERIFY(!IsDeniedExtension(u"notes.txt"));
        QVERIFY(!IsDeniedExtension(u"Makefile.txt"));
        QVERIFY(!IsDeniedExtension(u"dir.png/readme"));
        QVERIFY(!IsDeniedExtension(u".png"));
        QVERIFY(!IsDeniedExtension(u"a.pngx"));
        QVERIFY(!IsDeniedExtension(u"report.docx"));

        QCOMPARE(int(Sniff({}).kind_), int(SniffKind::Empty));
        QCOMPARE(int(Sniff("hello\r\nworld\t!\f").kind_), int(SniffKind::Text));
        QCOMPARE(int(Sniff(QStringLiteral("한글 텍스트").toUtf8()).kind_), int(SniffKind::Text));
        QCOMPARE(int(Sniff(QByteArray("abc\0def", 7)).kind_), int(SniffKind::Binary));
        QCOMPARE(int(Sniff("\x1b[31mred").kind_), int(SniffKind::Binary));
        QCOMPARE(Sniff(QByteArray("a\x01\x02z", 4)).controls_, qsizetype(2));
        const auto Utf16Le = QByteArray("\xff\xfe", 2) + Utf16(u"유니코드");
        QCOMPARE(int(Sniff(Utf16Le).kind_), int(SniffKind::Text));
        QVERIFY(Sniff(Utf16Le).utf16_);
        QCOMPARE(int(Sniff(QByteArray("\xff\xfe", 2) + Utf16(u"a\x0001")).kind_), int(SniffKind::Binary));
        const auto Cfb = Sniff(QByteArray("\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1\0\0", 10));
        QCOMPARE(int(Cfb.kind_), int(SniffKind::Document));
        QCOMPARE(int(Cfb.container_), int(ContainerKind::Cfb));
        QCOMPARE(int(Sniff(QByteArray("PK\x03\x04\x14\0", 6)).container_), int(ContainerKind::Zip));
        QCOMPARE(int(Sniff("%PDF-1.7\n").container_), int(ContainerKind::Pdf));
        QCOMPARE(int(Sniff(QByteArray(300, ' ') + "%PDF-1.4").container_), int(ContainerKind::Pdf));
        QCOMPARE(int(Sniff("{\\rtf1\\ansi hello}").container_), int(ContainerKind::Rtf));
        QCOMPARE(int(Sniff("<?xml version='1.0'?><FictionBook/>").container_), int(ContainerKind::Xml));
        // 앞 4 KB만 본다: 그 뒤의 NUL은 최종 디코딩이 거른다.
        auto Late = QByteArray(SniffBytes, 'a');
        Late += QByteArray("\0", 1);
        QCOMPARE(int(Sniff(Late).kind_), int(SniffKind::Text));
        QVERIFY(ContainerMatches(ExtractFormat::Doc, Cfb));
        QVERIFY(!ContainerMatches(ExtractFormat::Docx, Cfb));
        QVERIFY(ContainerMatches(ExtractFormat::Fb2, Sniff("<FictionBook>")));
        QCOMPARE(int(FormatFromExtension(u"HWP")), int(ExtractFormat::Hwp));
        QCOMPARE(int(FormatFromExtension(u"txt")), int(ExtractFormat::None));
        // RTF는 추출 워커로 읽지만 문서(office)가 아니라 텍스트 설정을 따른다.
        QCOMPARE(int(FormatFromExtension(u"Rtf")), int(ExtractFormat::Rtf));
        QVERIFY(!DocumentFormat(QStringLiteral("rtf")));
        QVERIFY(ContainerMatches(ExtractFormat::Rtf, Sniff("{\\rtf1\\ansi hello}")));
        QVERIFY(!ContainerMatches(ExtractFormat::Rtf, Sniff("plain text")));

        QTemporaryDir Dir;
        QVERIFY(Dir.isValid());
        const auto Write = [&](const QString& Name, const QByteArray& Data) {
            QFile File(Dir.filePath(Name));
            return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size();
        };
        const auto Text = QStringLiteral("본문 후보 텍스트\n").repeated(500).toUtf8();
        auto Binary = QByteArray(100 * 1024, 'b');
        Binary[10] = '\0';
        QVERIFY(Write("text.txt", Text) && Write("image.png", Text) && Write("blob.bin", Binary) && Write("legacy.doc", Binary));
        QByteArray Bytes;
        auto Read = ReadContentCandidate(Dir.filePath("text.txt"), Text.size(), false, Bytes);
        QCOMPARE(int(Read.verdict_), int(ReadVerdict::Read));
        QCOMPARE(Bytes, Text);
        for (const DWORD Flag : {FILE_ATTRIBUTE_OFFLINE, FILE_ATTRIBUTE_RECALL_ON_OPEN,
                 FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS, FILE_ATTRIBUTE_REPARSE_POINT}) {
            QVERIFY(!IsLocalFile(FILE_ATTRIBUTE_ARCHIVE | Flag));
            QVERIFY(!MediaCandidate("track.mp3", Flag));
        }
        const auto Path = Dir.filePath("text.txt");
        const auto Native = QDir::toNativeSeparators(Path).toStdWString();
        const auto Original = GetFileAttributesW(Native.c_str());
        QVERIFY(Original != INVALID_FILE_ATTRIBUTES);
        QVERIFY(SetFileAttributesW(Native.c_str(), Original | FILE_ATTRIBUTE_OFFLINE));
        for (const bool Document : {false, true}) {
            Read = ReadContentCandidate(Path, Text.size(), Document, Bytes);
            QCOMPARE(int(Read.verdict_), int(ReadVerdict::Denied));
            QVERIFY(!Read.opened_ && !Read.bytesRead_ && Bytes.isEmpty());
        }
        QVERIFY(!TagRangeSource(Path).Valid());
        QVERIFY(SetFileAttributesW(Native.c_str(), Original));
        QVERIFY(TagRangeSource(Path).Valid());
        Read = ReadContentCandidate(Path, Text.size(), false, Bytes);
        QCOMPARE(Bytes, Text);
        Read = ReadContentCandidate(Dir.filePath("image.png"), Text.size(), false, Bytes);
        QCOMPARE(int(Read.verdict_), int(ReadVerdict::Denied));
        QVERIFY(!Read.opened_);
        Read = ReadContentCandidate(Dir.filePath("blob.bin"), Binary.size(), false, Bytes);
        QCOMPARE(int(Read.verdict_), int(ReadVerdict::Binary));
        QCOMPARE(Read.bytesRead_, SniffBytes);
        QVERIFY(Bytes.isEmpty());
        Read = ReadContentCandidate(Dir.filePath("legacy.doc"), Binary.size(), true, Bytes);
        QCOMPARE(int(Read.verdict_), int(ReadVerdict::Read));
        QCOMPARE(Bytes.size(), Binary.size());
        Read = ReadContentCandidate(Dir.filePath("text.txt"), Text.size() - 1, false, Bytes);
        QCOMPARE(int(Read.verdict_), int(ReadVerdict::SizeChanged));
        Read = ReadContentCandidate(Dir.filePath("missing.txt"), 10, false, Bytes);
        QCOMPARE(int(Read.verdict_), int(ReadVerdict::Unreadable));
    }

    void ContentExtractLegacy()
    {
        struct Case { const char* name_; ExtractFormat format_; QByteArray bytes_; QString expected_; };
        const Case Cases[]{
            {"doc", ExtractFormat::Doc, MakeDoc(DocAnsi, DocUnicode()), DocExpected},
            {"doc-mini-stream", ExtractFormat::Doc, MakeDoc(DocAnsi, DocUnicode(), 0, 0), DocExpected},
            {"xls", ExtractFormat::Xls, MakeXls(), XlsExpected()},
            {"ppt", ExtractFormat::Ppt, MakePpt(), PptExpected},
            {"hwp", ExtractFormat::Hwp, MakeHwp(0x01), HwpExpected()},
            {"hwp-uncompressed", ExtractFormat::Hwp, MakeHwp(0x00), HwpExpected()},
            {"doc-rtf", ExtractFormat::Doc, RtfDoc, RtfExpected},
            // .rtf 자체도 같은 추출기로 읽는다(예전에는 원문 텍스트로 토큰화되어 \uN?·\'hh로 적힌 한글이 검색되지 않았다).
            {"rtf", ExtractFormat::Rtf, RtfDoc, RtfExpected},
            {"rtf-negative-unicode", ExtractFormat::Rtf,
                QByteArray("{\\rtf1\\ansi\\ansicpg949\\deff0{\\fonttbl{\\f0 Malgun Gothic;}}\\f0 marker \\u-10916?\\u-20992? end}"),
                QStringLiteral("marker 한글 end")},
            {"doc-word6", ExtractFormat::Doc, MakeWord6(QStringLiteral("워드 6 문서\r두 번째 문단\r")), QStringLiteral("워드 6 문서\n두 번째 문단")},
            {"doc-plain-text", ExtractFormat::Doc, QStringLiteral("plain text saved as doc\r\n두 번째 줄\r\n").toUtf8(), QStringLiteral("plain text saved as doc\n두 번째 줄")},
        };
        ExtractSupervisor Supervisor;
        const std::atomic_bool Cancel{false};
        for (const auto& Item : Cases) {
            QVERIFY2(!Item.bytes_.isEmpty(), Item.name_);
            const auto Local = ExtractInProcess(Item.bytes_, Item.format_, MaxExtractChars);
            QVERIFY2(Local.status_ == ExtractStatus::Success, qPrintable(QString::fromLatin1(Item.name_) + ' ' + Describe(Local)));
            QCOMPARE(Local.text_, Item.expected_);
            // 같은 문서를 실제 샌드박스 워커(제한 토큰 + Low IL + Job)로: 구조적 저장소와 raw inflate가 그 안에서 동작해야 한다.
            const auto Remote = Supervisor.Extract(QByteArrayView(Item.bytes_), Item.format_, MaxExtractChars, Cancel);
            QVERIFY2(Remote.status_ == ExtractStatus::Success, qPrintable(QString::fromLatin1(Item.name_) + ' ' + Describe(Remote)));
            QCOMPARE(Remote.text_, Item.expected_);
        }
        // 상주 워커 하나가 모든 문서를 처리했다.
        QCOMPARE(Supervisor.Stats().started_, quint64(1));
        QCOMPARE(Supervisor.Stats().documents_, quint64(std::size(Cases)));
        // v1 1회성 경로도 같은 자체 추출기를 쓴다(IFilter 대신).
        QCOMPARE(hc::index::ExtractDocument("doc", Cases[0].bytes_, Cancel), DocExpected);
        QCOMPARE(hc::index::ExtractDocument("hwp", Cases[4].bytes_, Cancel), HwpExpected());

        struct Protected { const char* name_; ExtractFormat format_; QByteArray bytes_; ExtractFailure failure_; const char* reason_; };
        const Protected Locked[]{
            {"doc-encrypted", ExtractFormat::Doc, MakeDoc(DocAnsi, DocUnicode(), 0x0100), ExtractFailure::Encrypted, "doc-encrypted"},
            {"xls-filepass", ExtractFormat::Xls, MakeXls(true), ExtractFailure::Encrypted, "xls-encrypted"},
            {"ppt-encrypted", ExtractFormat::Ppt, MakePpt(true), ExtractFailure::Encrypted, "ppt-encrypted"},
            {"hwp-password", ExtractFormat::Hwp, MakeHwp(0x03), ExtractFailure::Encrypted, "hwp-password"},
            {"hwp-distribution", ExtractFormat::Hwp, MakeHwp(0x05), ExtractFailure::Encrypted, "hwp-distribution"},
            {"hwp-drm", ExtractFormat::Hwp, MakeHwp(0x11), ExtractFailure::Encrypted, "hwp-drm"},
            {"doc-not-cfb", ExtractFormat::Doc, QByteArray("\x06\xc1\xa4\xb1\0\0\x01\x02 unknown wrapper", 24), ExtractFailure::Unsupported, "not-cfb"},
            {"xlsx-encrypted", ExtractFormat::Xlsx, [] {
                CfbBuilder Cfb;
                return Cfb.Add("EncryptionInfo", QByteArray(64, '\x04')) && Cfb.Add("EncryptedPackage", QByteArray(4096, '\x7f')) ? Cfb.Finish() : QByteArray();
            }(), ExtractFailure::Encrypted, "ooxml-encrypted"},
            {"xlsx-not-zip", ExtractFormat::Xlsx, QByteArray(512, 'B'), ExtractFailure::Corrupt, "not-zip"},
        };
        for (const auto& Item : Locked) {
            QVERIFY2(!Item.bytes_.isEmpty(), Item.name_);
            const auto Result = Supervisor.Extract(QByteArrayView(Item.bytes_), Item.format_, MaxExtractChars, Cancel);
            QVERIFY2(Result.status_ == ExtractStatus::Failed && Result.failure_ == Item.failure_ && Result.reason_ == QLatin1StringView(Item.reason_),
                qPrintable(QString::fromLatin1(Item.name_) + ' ' + Describe(Result)));
            QVERIFY(Result.text_.isEmpty());
        }
        QCOMPARE(Supervisor.Stats().started_, quint64(1));
    }

    void ContentExtractMalformed()
    {
        const auto Doc = MakeDoc(DocAnsi, DocUnicode());
        QVERIFY(!Doc.isEmpty());
        const auto Entry = FindEntry(Doc, u"WordDocument");
        QVERIFY(Entry > 0);
        const auto Start = Get32(Doc, Entry + 0x74);
        QVERIFY(Get32(Doc, Entry + 0x78) >= 4096);   // 일반 섹터(FAT 체인)에 있는 스트림

        struct Case { const char* name_; ExtractFormat format_; QByteArray bytes_; };
        std::vector<Case> Cases;
        Cases.push_back({"cfb-truncated", ExtractFormat::Doc, Doc.left(1536)});
        Cases.push_back({"cfb-header-only", ExtractFormat::Doc, Doc.left(512)});
        auto Loop = Doc;
        Put32(Loop, FatSlot(Loop, Start), Start);        // 섹터 체인이 자기 자신을 가리킨다
        Cases.push_back({"cfb-fat-self-loop", ExtractFormat::Doc, Loop});
        auto Cycle = Doc;
        const auto Next = Get32(Cycle, FatSlot(Cycle, Start));
        Put32(Cycle, FatSlot(Cycle, Next), Start);       // 두 섹터가 서로를 가리킨다
        Cases.push_back({"cfb-fat-cycle", ExtractFormat::Doc, Cycle});
        auto Huge = Doc;
        Put32(Huge, Entry + 0x78, 0x7FFFFFF0u);          // 거대 스트림 길이
        Cases.push_back({"cfb-huge-stream", ExtractFormat::Doc, Huge});
        auto Directory = Doc;
        Put32(Directory, 0x30, 0x00FFFFFFu);             // 디렉터리 시작 섹터가 파일 밖
        Cases.push_back({"cfb-directory-range", ExtractFormat::Doc, Directory});
        Cases.push_back({"xls-record-length", ExtractFormat::Xls, MakeXls(false, true)});
        Cases.push_back({"ppt-record-length", ExtractFormat::Ppt, MakePpt(false, true)});
        Cases.push_back({"hwp-record-length", ExtractFormat::Hwp, MakeHwp(0x01, 10, false, true)});
        Cases.push_back({"hwp-deflate-truncated", ExtractFormat::Hwp, MakeHwp(0x01, 200, true)});
        auto Fib = MakeDoc(DocAnsi, DocUnicode());
        // CLX 위치를 표 스트림 밖으로
        {
            CfbBuilder Builder;
            QByteArray Word(0x600, '\0');
            Put16(Word, 0x00, 0xA5EC);
            Put16(Word, 0x02, 0x00C1);
            Put16(Word, 0x0A, 0x0200);
            Put16(Word, 0x20, 14);
            Put16(Word, 0x3E, 22);
            Put16(Word, 0x98, 0x5D);
            Put32(Word, 0x1A2, 0x10000);
            Put32(Word, 0x1A6, 64);
            QVERIFY(Builder.Add("WordDocument", Word) && Builder.Add("1Table", QByteArray(32, '\0')));
            Fib = Builder.Finish();
        }
        Cases.push_back({"doc-clx-range", ExtractFormat::Doc, Fib});
        // ZIP: 잘못된 지역 머리 오프셋, 항목 수 상한, 선언 크기 불일치.
        const auto Xlsx = MakeXlsx(QStringLiteral("zip body"));
        const auto Central = Xlsx.lastIndexOf(QByteArray("PK\x01\x02", 4));
        const auto End = Xlsx.lastIndexOf(QByteArray("PK\x05\x06", 4));
        QVERIFY(Central > 0 && End > Central);
        auto BadOffset = Xlsx;
        Put32(BadOffset, Central + 42, quint32(Xlsx.size() - 10));
        Cases.push_back({"zip-local-offset", ExtractFormat::Xlsx, BadOffset});
        auto ManyEntries = Xlsx;
        Put16(ManyEntries, End + 8, 20000);
        Put16(ManyEntries, End + 10, 20000);
        Cases.push_back({"zip-entry-count", ExtractFormat::Xlsx, ManyEntries});
        auto SizeLie = Xlsx;
        Put32(SizeLie, Central + 24, Get32(SizeLie, Central + 24) + 100);
        Cases.push_back({"zip-size", ExtractFormat::Xlsx, SizeLie});
        Cases.push_back({"zip-truncated", ExtractFormat::Docx, Xlsx.left(Xlsx.size() / 2)});

        ExtractSupervisor Supervisor;
        const std::atomic_bool Cancel{false};
        for (const auto& Item : Cases) {
            QVERIFY2(!Item.bytes_.isEmpty(), Item.name_);
            QElapsedTimer Time;
            Time.start();
            const auto Result = Supervisor.Extract(QByteArrayView(Item.bytes_), Item.format_, MaxExtractChars, Cancel);
            const auto Message = QString::fromLatin1(Item.name_) + ' ' + Describe(Result);
            qInfo().noquote() << "malformed" << Message << Time.elapsed() << "ms";
            // 실패 사유로 끝나야 하고, 충돌·시간 초과(무한 루프)가 아니어야 한다.
            QVERIFY2(Result.status_ == ExtractStatus::Failed, qPrintable(Message));
            QVERIFY2(Result.failure_ == ExtractFailure::Corrupt || Result.failure_ == ExtractFailure::TooLarge
                || Result.failure_ == ExtractFailure::Unsupported, qPrintable(Message));
            QVERIFY2(Time.elapsed() < 2000, qPrintable(Message));
            // 같은 바이트를 이 프로세스에서 직접 풀어도 같은 판정이다(파서가 입력에만 의존).
            const auto Local = ExtractInProcess(Item.bytes_, Item.format_, MaxExtractChars);
            QVERIFY2(Local.failure_ == Result.failure_, qPrintable(Message + " local " + Describe(Local)));
        }
        QCOMPARE(Supervisor.Stats().crashes_, quint64(0));
        QCOMPARE(Supervisor.Stats().timeouts_, quint64(0));
        QCOMPARE(Supervisor.Stats().started_, quint64(1));
    }

    void ContentWorkerCrash()
    {
        const auto Doc = MakeDoc(DocAnsi, DocUnicode());
        QVERIFY(!Doc.isEmpty());
        const QByteArray Probe("x");
        const std::atomic_bool Cancel{false};
        {
            // 훅을 켜지 않은 감독은 시험 형식을 워커에 보내지 않는다.
            ExtractSupervisor Product;
            const auto Refused = Product.Extract(QByteArrayView(Probe), ExtractFormat::TestCrash, 100, Cancel);
            QCOMPARE(int(Refused.failure_), int(ExtractFailure::Unsupported));
            QCOMPARE(Product.Stats().started_, quint64(0));
        }
        ExtractSupervisor::Options Options;
        Options.testHooks_ = true;
        Options.timeoutMs_ = 1500;
        ExtractSupervisor Supervisor(Options);
        const auto Good = [&] {
            const auto Result = Supervisor.Extract(QByteArrayView(Doc), ExtractFormat::Doc, MaxExtractChars, Cancel);
            return Result.status_ == ExtractStatus::Success && Result.text_ == DocExpected;
        };
        QVERIFY(Good());
        QCOMPARE(Supervisor.Stats().started_, quint64(1));

        // 충돌(pdfium 0xC0000409과 같은 종료) → 사유 "충돌", 다음 문서는 새 워커가 정상 처리.
        const auto Crash = Supervisor.Extract(QByteArrayView(Probe), ExtractFormat::TestCrash, 100, Cancel);
        QVERIFY2(Crash.failure_ == ExtractFailure::Crash, qPrintable(Describe(Crash)));
        QCOMPARE(Crash.reason_, QStringLiteral("exit 0xc0000409"));
        QVERIFY(Good());
        QCOMPARE(Supervisor.Stats().started_, quint64(2));

        // 무한 루프 → 감독이 잰 제한 시간에 "시간 초과".
        QElapsedTimer Time;
        Time.start();
        const auto Hang = Supervisor.Extract(QByteArrayView(Probe), ExtractFormat::TestHang, 100, Cancel);
        QVERIFY2(Hang.failure_ == ExtractFailure::Timeout, qPrintable(Describe(Hang)));
        QVERIFY(Time.elapsed() >= 1500 && Time.elapsed() < 4000);
        QVERIFY(Good());
        QCOMPARE(Supervisor.Stats().started_, quint64(3));

        // Job 메모리 한도(192 MB) → "메모리 한도", 다음 문서 정상.
        const auto Memory = Supervisor.Extract(QByteArrayView(Probe), ExtractFormat::TestMemory, 100, Cancel);
        QVERIFY2(Memory.failure_ == ExtractFailure::MemoryLimit, qPrintable(Describe(Memory)));
        QVERIFY(Good());
        const auto Stats = Supervisor.Stats();
        QCOMPARE(Stats.crashes_, quint64(1));
        QCOMPARE(Stats.timeouts_, quint64(1));
        QCOMPARE(Stats.memoryLimits_, quint64(1));
        QCOMPARE(Stats.started_, quint64(4));

        // 콘텐츠 키가 같으면 같은 실행 안에서 다시 열지 않는다.
        const QByteArray Key(32, '\x5a');
        QCOMPARE(int(Supervisor.Extract(QByteArrayView(Probe), ExtractFormat::TestCrash, 100, Cancel, Key).failure_), int(ExtractFailure::Crash));
        QCOMPARE(int(Supervisor.Extract(QByteArrayView(Probe), ExtractFormat::TestCrash, 100, Cancel, Key).failure_), int(ExtractFailure::Crash));
        QCOMPARE(Supervisor.Stats().crashes_, quint64(2));
        QCOMPARE(Supervisor.Stats().cacheHits_, quint64(1));

        // 취소: 무한 루프 중인 워커를 끝내고 "취소"를 돌려준다.
        std::atomic_bool Stop{false};
        auto Cancelled = std::async(std::launch::async, [&] { return Supervisor.Extract(QByteArrayView(Probe), ExtractFormat::TestHang, 100, Stop); });
        QThread::msleep(200);
        Stop = true;
        QCOMPARE(int(Cancelled.get().failure_), int(ExtractFailure::Cancelled));
        QVERIFY(Good());

        // N개마다 새 워커, 유휴 종료 뒤 자동 재기동.
        ExtractSupervisor::Options Recycle;
        Recycle.recycleAfter_ = 3;
        Recycle.idleExitMs_ = 1000;
        ExtractSupervisor Short(Recycle);
        for (int I = 0; I < 7; ++I) {
            const auto Result = Short.Extract(QByteArrayView(Doc), ExtractFormat::Doc, MaxExtractChars, Cancel);
            QVERIFY2(Result.status_ == ExtractStatus::Success, qPrintable(Describe(Result)));
        }
        QCOMPARE(Short.Stats().started_, quint64(3));
        QCOMPARE(Short.Stats().recycled_, quint64(2));
        QThread::msleep(1600);
        QVERIFY(Short.Extract(QByteArrayView(Doc), ExtractFormat::Doc, MaxExtractChars, Cancel).Ok());
        QCOMPARE(Short.Stats().started_, quint64(4));

        // 여러 스레드: 슬롯 2개를 스레드 4개가 나눠 쓴다.
        ExtractSupervisor::Options Pool;
        Pool.slots_ = 2;
        ExtractSupervisor Shared(Pool);
        std::vector<std::future<int>> Workers;
        for (int T = 0; T < 4; ++T) {
            Workers.push_back(std::async(std::launch::async, [&] {
                int Ok = 0;
                for (int I = 0; I < 5; ++I) {
                    const auto Result = Shared.Extract(QByteArrayView(Doc), ExtractFormat::Doc, MaxExtractChars, Cancel);
                    Ok += Result.status_ == ExtractStatus::Success && Result.text_ == DocExpected;
                }
                return Ok;
            }));
        }
        int Total = 0;
        for (auto& Worker : Workers) Total += Worker.get();
        QCOMPARE(Total, 20);
        QCOMPARE(Shared.Stats().started_, quint64(2));
    }

    void ContentTruncate()
    {
        ExtractSupervisor Supervisor;
        const std::atomic_bool Cancel{false};
        const auto Long = QStringLiteral("가나다라마바사아자차카타파하").repeated(400);
        const auto Doc = MakeDoc({}, Long);
        QVERIFY(!Doc.isEmpty());
        auto Result = Supervisor.Extract(QByteArrayView(Doc), ExtractFormat::Doc, 1000, Cancel);
        QVERIFY2(Result.status_ == ExtractStatus::Truncated, qPrintable(Describe(Result)));
        QCOMPARE(Result.text_, Long.left(1000));
        // 상한에 딱 맞으면 잘림이 아니다.
        Result = Supervisor.Extract(QByteArrayView(Doc), ExtractFormat::Doc, quint32(Long.size()), Cancel);
        QVERIFY2(Result.status_ == ExtractStatus::Success, qPrintable(Describe(Result)));
        QCOMPARE(Result.text_, Long);

        const auto Hwp = MakeHwp(0x01, 400);
        Result = Supervisor.Extract(QByteArrayView(Hwp), ExtractFormat::Hwp, 2000, Cancel);
        QVERIFY2(Result.status_ == ExtractStatus::Truncated, qPrintable(Describe(Result)));
        QCOMPARE(Result.text_, HwpExpected(400).left(2000));

        const auto Xlsx = MakeXlsx(Long);
        Result = Supervisor.Extract(QByteArrayView(Xlsx), ExtractFormat::Xlsx, 1500, Cancel);
        QVERIFY2(Result.status_ == ExtractStatus::Truncated, qPrintable(Describe(Result)));
        QCOMPARE(Result.text_, Long.left(1500));
        Result = Supervisor.Extract(QByteArrayView(Xlsx), ExtractFormat::Xlsx, MaxExtractChars, Cancel);
        QVERIFY2(Result.status_ == ExtractStatus::Success, qPrintable(Describe(Result)));
        QCOMPARE(Result.text_, Long + QStringLiteral("\ninline cell"));

        // v1 경로: 출력 상한(2M 자)을 넘는 xlsx도 빈 결과 대신 앞부분을 돌려준다(D: 상한 초과 xlsx 53개의 경우).
        const auto Huge = MakeXlsx(QStringLiteral("abcdefghij").repeated(210000));
        const auto Text = hc::index::ExtractDocument("xlsx", Huge, Cancel);
        QCOMPARE(Text.size(), qsizetype(MaxExtractChars));
        QVERIFY(Text.startsWith(u"abcdefghijabc"));
    }

    // 로컬 실측(설계 P4 완료 조건). 입력은 연구 scan.py 매니페스트(플래그 \t 크기 \t 확장자 \t 경로).
    //   HC_EXTRACT_MEASURE       매니페스트 경로 (없으면 건너뜀)
    //   HC_EXTRACT_MEASURE_OUT   집계를 쓸 폴더 (extract-open.txt, extract-docs.txt, extract-docs.jsonl)
    //   HC_EXTRACT_MEASURE_MODE  open | docs | all (기본 all)
    //   HC_EXTRACT_MEASURE_RUNS  문서 추출 반복 횟수 (기본 2)
    // 개인 정보: 경로·파일 이름·본문은 어디에도 쓰지 않는다. 개수·바이트·시간·사유 코드만 남긴다.
    // QTest의 함수 시간 제한(기본 5분)을 넘으므로 QTEST_FUNCTION_TIMEOUT을 크게 주고 돌린다.
    void ContentExtractMeasure()
    {
        const auto Manifest = qEnvironmentVariable("HC_EXTRACT_MEASURE");
        if (Manifest.isEmpty()) QSKIP("HC_EXTRACT_MEASURE가 없으면 건너뛴다");
        const QDir Out(qEnvironmentVariable("HC_EXTRACT_MEASURE_OUT", QDir::currentPath()));
        // status: 상주 워커로 한 번만 돌려 형식별 상태·사유만 다시 센다(extract-docs-status.txt).
        const auto Mode = qEnvironmentVariable("HC_EXTRACT_MEASURE_MODE", "all");
        const bool StatusOnly = Mode == u"status";
        const int Runs = StatusOnly ? 1 : std::max(1, qEnvironmentVariableIntValue("HC_EXTRACT_MEASURE_RUNS") ? qEnvironmentVariableIntValue("HC_EXTRACT_MEASURE_RUNS") : 2);
        constexpr qint64 TextLimit = 512 * 1024;        // 제품 기본 maxFileKb
        constexpr qint64 DocumentLimit = 16 << 20;      // 연구 extract_bench와 같은 문서 크기 상한
        struct Item { QByteArray path_; qint64 size_; QByteArray ext_; };
        std::vector<Item> Texts, Documents;
        {
            QFile File(Manifest);
            QVERIFY(File.open(QIODevice::ReadOnly));
            while (!File.atEnd()) {
                auto Line = File.readLine();
                if (Line.endsWith('\n')) Line.chop(1);
                const auto First = Line.indexOf('\t'), Second = Line.indexOf('\t', First + 1), Third = Line.indexOf('\t', Second + 1);
                if (First != 1 || Second < 0 || Third < 0 || Line[0] != '-') continue;
                const auto Size = Line.mid(First + 1, Second - First - 1).toLongLong();
                auto Ext = Line.mid(Second + 1, Third - Second - 1);
                if (Size <= 0) continue;
                const bool Document = FormatFromExtension(QString::fromUtf8(Ext)) != ExtractFormat::None;
                if (Document && Size <= DocumentLimit) Documents.push_back({Line.mid(Third + 1), Size, std::move(Ext)});
                else if (!Document && Size <= TextLimit) Texts.push_back({Line.mid(Third + 1), Size, std::move(Ext)});
            }
        }
        qInfo() << "measure candidates text" << Texts.size() << "documents" << Documents.size();
        const auto WriteText = [&](const QString& Name, const QByteArray& Text, bool Append) {
            QFile File(Out.filePath(Name));
            if (File.open(Append ? QIODevice::Append : QIODevice::WriteOnly | QIODevice::Truncate)) File.write(Text);
        };

        if (Mode == u"open" || Mode == u"all") {
            // 기존 규칙(contentIndex.cpp:439-454): 후보마다 열고 끝까지 읽은 뒤 판정. 열기 = 후보 수, 읽기 = 크기 합(입출력 없이 셈).
            // 새 규칙: 거부 목록이면 열지 않음 → 앞 4 KB 스니프 → 텍스트 후보만 나머지 읽기(ReadContentCandidate를 실제로 돈다).
            quint64 OldOpens = Texts.size(), OldBytes = 0;
            for (const auto& Entry : Texts) OldBytes += quint64(Entry.size_);
            struct Tally { quint64 opens_ = 0, bytes_ = 0, denied_ = 0, deniedBytes_ = 0, binary_ = 0, binaryBytes_ = 0, text_ = 0, changed_ = 0, unreadable_ = 0; };
            const int Threads = std::max(1, qEnvironmentVariableIntValue("HC_EXTRACT_MEASURE_THREADS") ? qEnvironmentVariableIntValue("HC_EXTRACT_MEASURE_THREADS") : 16);
            std::vector<Tally> Tallies;
            Tallies.resize(size_t(Threads));
            std::atomic<size_t> Next{0};
            QElapsedTimer Time;
            Time.start();
            std::vector<std::thread> Pool;
            for (int T = 0; T < Threads; ++T) {
                Pool.emplace_back([&, T] {
                    auto& Mine = Tallies[size_t(T)];
                    QByteArray Bytes;
                    for (size_t I = Next++; I < Texts.size(); I = Next++) {
                        const auto& Entry = Texts[I];
                        const auto Read = ReadContentCandidate(QString::fromUtf8(Entry.path_), Entry.size_, false, Bytes);
                        Mine.opens_ += Read.opened_;
                        Mine.bytes_ += quint64(std::max<qint64>(0, Read.bytesRead_));
                        switch (Read.verdict_) {
                        case ReadVerdict::Denied: ++Mine.denied_; Mine.deniedBytes_ += quint64(Entry.size_); break;
                        case ReadVerdict::Binary: ++Mine.binary_; Mine.binaryBytes_ += quint64(Entry.size_); break;
                        case ReadVerdict::Read: ++Mine.text_; break;
                        case ReadVerdict::SizeChanged: ++Mine.changed_; break;
                        default: ++Mine.unreadable_; break;
                        }
                    }
                });
            }
            for (auto& Thread : Pool) Thread.join();
            Tally Sum;
            for (const auto& Part : Tallies) {
                Sum.opens_ += Part.opens_; Sum.bytes_ += Part.bytes_; Sum.denied_ += Part.denied_; Sum.deniedBytes_ += Part.deniedBytes_;
                Sum.binary_ += Part.binary_; Sum.binaryBytes_ += Part.binaryBytes_; Sum.text_ += Part.text_; Sum.changed_ += Part.changed_;
                Sum.unreadable_ += Part.unreadable_;
            }
            constexpr double GiB = 1024.0 * 1024.0 * 1024.0;
            const auto Report = QStringLiteral(
                "P4 open/read measurement (D: manifest, flag '-', non-document, 0 < size <= 512 KiB)\n"
                "candidates            %1\n"
                "old rule  opens       %2   read %3 GiB\n"
                "new rule  opens       %4   read %5 GiB\n"
                "opens change          %6 %\n"
                "read change           %7 %\n"
                "denied (not opened)   %8 files, %9 GiB\n"
                "sniff binary (4 KB)   %10 files, %11 GiB of file size\n"
                "text candidates read  %12\n"
                "size changed          %13   unreadable %14\n"
                "wall                  %15 s, threads %16\n")
                .arg(Texts.size()).arg(OldOpens).arg(OldBytes / GiB, 0, 'f', 2).arg(Sum.opens_).arg(Sum.bytes_ / GiB, 0, 'f', 2)
                .arg((double(Sum.opens_) / double(std::max<quint64>(1, OldOpens)) - 1.0) * 100.0, 0, 'f', 1)
                .arg((double(Sum.bytes_) / double(std::max<quint64>(1, OldBytes)) - 1.0) * 100.0, 0, 'f', 1)
                .arg(Sum.denied_).arg(Sum.deniedBytes_ / GiB, 0, 'f', 2).arg(Sum.binary_).arg(Sum.binaryBytes_ / GiB, 0, 'f', 2)
                .arg(Sum.text_).arg(Sum.changed_).arg(Sum.unreadable_).arg(Time.elapsed() / 1000.0, 0, 'f', 1).arg(Threads);
            qInfo().noquote() << Report;
            WriteText("extract-open.txt", Report.toUtf8(), false);
        }

        if (Mode == u"docs" || Mode == u"all" || StatusOnly) {
            const auto ThreadCpu = [] {
                FILETIME Created{}, Exited{}, Kernel{}, User{};
                GetThreadTimes(GetCurrentThread(), &Created, &Exited, &Kernel, &User);
                const auto Value = [](const FILETIME& Time) { return (quint64(Time.dwHighDateTime) << 32) | Time.dwLowDateTime; };
                return Value(Kernel) + Value(User);
            };
            const std::atomic_bool Cancel{false};
            QByteArray Lines;
            // 확장자 → 상태·사유 → 개수 (첫 반복의 상주 워커 결과)
            std::map<QByteArray, std::map<QString, int>> Breakdown;
            std::map<QByteArray, int> OneShotEmpty;
            for (int Run = 0; Run < Runs; ++Run) {
                for (const bool Resident : {false, true}) {
                    if (StatusOnly && !Resident) continue;
                    ExtractSupervisor Supervisor;
                    quint64 ChildCpu = 0, ParentCpu = 0, Docs = 0, Bytes = 0, Failed = 0, Truncated = 0, Chars = 0;
                    qint64 Wall = 0;
                    for (const auto& Entry : Documents) {
                        QFile File(QString::fromUtf8(Entry.path_));
                        if (!File.open(QIODevice::ReadOnly)) continue;
                        const auto Data = File.readAll();
                        if (Data.size() != Entry.size_) continue;
                        const auto Ext = QString::fromUtf8(Entry.ext_).toLower();
                        QElapsedTimer Time;
                        Time.start();
                        const auto Before = ThreadCpu();
                        if (Resident) {
                            const auto Result = Supervisor.Extract(QByteArrayView(Data), FormatFromExtension(Ext), MaxExtractChars, Cancel);
                            ParentCpu += ThreadCpu() - Before;
                            ChildCpu += Result.cpu100ns_;
                            Failed += !Result.Ok();
                            Truncated += Result.status_ == ExtractStatus::Truncated;
                            Chars += quint64(Result.text_.size());
                            if (Run == 0) {
                                const auto Key = Result.status_ == ExtractStatus::Success ? QStringLiteral("success")
                                    : Result.status_ == ExtractStatus::Truncated ? QStringLiteral("truncated")
                                    : FailureName(Result.failure_).toString() + u':' + Result.reason_;
                                ++Breakdown[Ext.toUtf8()][Key];
                            }
                        } else {
                            quint64 Cpu = 0;
                            const auto Text = hc::index::ExtractDocument(Ext, Data, Cancel, &Cpu);
                            ParentCpu += ThreadCpu() - Before;
                            ChildCpu += Cpu;
                            Chars += quint64(Text.size());
                            if (Text.isEmpty()) {
                                ++Failed;
                                if (Run == 0) ++OneShotEmpty[Ext.toUtf8()];
                            }
                        }
                        Wall += Time.elapsed();
                        ++Docs;
                        Bytes += quint64(Data.size());
                    }
                    const auto Stats = Supervisor.Stats();
                    const auto Line = QStringLiteral("{\"run\":%1,\"mode\":\"%2\",\"docs\":%3,\"inputMB\":%4,\"childCpuMs\":%5,\"parentCpuMs\":%6,"
                        "\"wallMs\":%7,\"childCpuPerDocMs\":%8,\"parentCpuPerDocMs\":%9,\"wallPerDocMs\":%10,\"empty\":%11,\"truncated\":%12,"
                        "\"chars\":%13,\"workersStarted\":%14,\"crashes\":%15,\"timeouts\":%16,\"memoryLimits\":%17}\n")
                        .arg(Run).arg(Resident ? "resident" : "oneshot").arg(Docs).arg(Bytes / 1048576.0, 0, 'f', 1)
                        .arg(ChildCpu / 1e4, 0, 'f', 1).arg(ParentCpu / 1e4, 0, 'f', 1).arg(Wall)
                        .arg(ChildCpu / 1e4 / double(std::max<quint64>(1, Docs)), 0, 'f', 2)
                        .arg(ParentCpu / 1e4 / double(std::max<quint64>(1, Docs)), 0, 'f', 2)
                        .arg(double(Wall) / double(std::max<quint64>(1, Docs)), 0, 'f', 2)
                        .arg(Failed).arg(Truncated).arg(Chars).arg(Stats.started_).arg(Stats.crashes_).arg(Stats.timeouts_).arg(Stats.memoryLimits_);
                    qInfo().noquote() << Line.trimmed();
                    Lines += Line.toUtf8();
                }
            }
            if (!StatusOnly) WriteText("extract-docs.jsonl", Lines, false);
            QByteArray Summary = "P4 document extraction by extension (resident worker, run 0; reason codes only)\n";
            for (const auto& [Ext, Kinds] : Breakdown) {
                Summary += Ext + ":";
                for (const auto& [Kind, Count] : Kinds) Summary += " " + Kind.toUtf8() + "=" + QByteArray::number(Count);
                Summary += "\n";
            }
            Summary += "one-shot empty results by extension (run 0):";
            for (const auto& [Ext, Count] : OneShotEmpty) Summary += " " + Ext + "=" + QByteArray::number(Count);
            Summary += "\n";
            qInfo().noquote() << Summary;
            WriteText(StatusOnly ? "extract-docs-status.txt" : "extract-docs.txt", Summary, false);
        }
    }

    void ContentTagRanges()
    {
        using namespace hc::index::content;
        QTemporaryDir Temp;
        QVERIFY(Temp.isValid());
        const auto Path = Temp.filePath("input.flac");
        QVERIFY(QFile::copy(QFINDTESTDATA("data/tags/core/sample.flac"), Path));
        std::atomic_bool Cancel{false};
        TagRangeSource Source(Path);
        QVERIFY(Source.Valid());
        const auto Size = Source.Key().rev_.size_;
        std::array<char, RangeBytes> Block{};
        DWORD Done{};
        const auto Read = [&](qint64 At, qint64 N) {
            return Source.Read(At, N, Block.data(), Done, Cancel, QDeadlineTimer(5000));
        };
        QCOMPARE(Read(INT64_MAX - 2, 3), ExtractFailure::Corrupt);
        QCOMPARE(Read(-1, 1), ExtractFailure::Corrupt);
        QCOMPARE(Read(Size - 1, 9), ExtractFailure::None);
        QCOMPARE(Done, 1u);
        QCOMPARE(Read(Size, 1), ExtractFailure::None);
        QCOMPARE(Done, 0u);
        QCOMPARE(Read(0, RangeBytes + 1), ExtractFailure::TooLarge);
        for (int I = Source.Requests(); I < MaxRanges; ++I) QCOMPARE(Read(Size, 1), ExtractFailure::None);
        QCOMPARE(Read(0, 1), ExtractFailure::TooLarge);
        {
            QFile Big(Temp.filePath("block"));
            QVERIFY(Big.open(QIODevice::WriteOnly) && Big.resize(RangeBytes));
            Big.close();
            TagRangeSource Limited(Big.fileName());
            for (int I = 0; I < 128; ++I)
                QCOMPARE(Limited.Read(0, RangeBytes, Block.data(), Done, Cancel, QDeadlineTimer(5000)), ExtractFailure::None);
            QCOMPARE(Limited.Bytes(), meta::limits::IndexReadBytes);
            QCOMPARE(Limited.Read(0, 1, Block.data(), Done, Cancel, QDeadlineTimer(5000)), ExtractFailure::TooLarge);
        }
        ExtractSupervisor::Options Settings;
        Settings.testHooks_ = true;
        Settings.recycleAfter_ = 1;
        ExtractSupervisor Worker(Settings);
        const auto Good = [&] {
            TagRangeSource Input(Path);
            const auto Result = Worker.ExtractTags(Input, "flac", Cancel);
            if (!Result.Ok()) qInfo() << "METRIC failure" << int(Result.failure_) << Result.reason_ << Input.Bytes();
            return Result.Ok() && Input.Bytes() && Result.text_.contains("tag.title");
        };
        QVERIFY(Good());
        const auto Pid = Worker.Stats().workerPid_;
        HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, Pid);
        QVERIFY(Snapshot != INVALID_HANDLE_VALUE);
        const auto Release = qScopeGuard([&] { CloseHandle(Snapshot); });
        MODULEENTRY32W Module{sizeof(Module)};
        QVERIFY(Module32FirstW(Snapshot, &Module));
        QStringList Loaded;
        const auto Root = QCoreApplication::applicationDirPath().toLower() + '/';
        do {
            const auto Name = QDir::fromNativeSeparators(QString::fromWCharArray(Module.szExePath)).toLower();
            if (Name.startsWith(Root + "addons/") || Name.startsWith(Root + "libs/")) Loaded.append(Name.sliced(Root.size()));
            QVERIFY(!Name.endsWith(".wdx") && !Name.endsWith(".wdx64") && !Name.contains("exiftool") && !Name.contains("hc-xmp"));
            if (Name.endsWith("/libheif.dll")) QVERIFY(Name == Root + "libs/libheif/libheif.dll");
        } while (Module32NextW(Snapshot, &Module));
        Loaded.sort();
        QVERIFY(Loaded == QStringList({"addons/wdx/hypertag/hc_tag_core.dll", "libs/libheif/libheif.dll"}));
        QVERIFY(Good());
        QCOMPARE(Worker.Stats().recycled_, 1ull);
        QVERIFY(Worker.Stats().peakWorkerBytes_ < (192ull << 20));
        TagRangeSource Delayed(Path);
        auto Pending = std::async(std::launch::async, [&] { return Worker.ExtractTags(Delayed, "delay", Cancel); });
        QThread::msleep(100);
        Cancel = true;
        QCOMPARE(Pending.get().failure_, ExtractFailure::Cancelled);
        Cancel = false;
        QVERIFY(Good());
        TagRangeSource Changed(Path);
        Pending = std::async(std::launch::async, [&] { return Worker.ExtractTags(Changed, "delay", Cancel); });
        QThread::msleep(100);
        QFile File(Path);
        QVERIFY(File.open(QIODevice::Append) && File.write("x") == 1);
        File.close();
        QCOMPARE(Pending.get().reason_, QStringLiteral("range-changed"));
        TagRangeSource Next(Path);
        Settings.timeoutMs_ = 150;
        QCOMPARE(ExtractSupervisor(Settings).ExtractTags(Next, "delay", Cancel).failure_, ExtractFailure::Timeout);
        Settings.timeoutMs_ = 5000;
        Settings.testVersion_ = 1;
        QCOMPARE(ExtractSupervisor(Settings).ExtractTags(Next, "flac", Cancel).failure_, ExtractFailure::Crash);
        QCOMPARE(RunExtractWorker(1, 1, 1, false, 1), 2);

        // 시험 복사본에서만 DLL 끝에 한 바이트를 붙인다. 로드 가능한 PE라도 기본 해시가 아니면 거절한다.
        QTemporaryDir Bundle;
        QVERIFY(Bundle.isValid());
        const auto Core = QStringLiteral("Addons/WDX/HyperTag/hc_tag_core.dll");
        const auto Heif = QStringLiteral("Libs/libheif/libheif.dll");
        for (const auto& Relative : QStringList{"hc-indexd.exe", "Qt6Core.dll", "Qt6Network.dll", Core, Heif}) {
            const auto To = Bundle.filePath(Relative);
            QVERIFY(QDir().mkpath(QFileInfo(To).path()) && QFile::copy(Root + Relative, To));
        }
        Settings.testVersion_ = 0;
        Settings.executable_ = Bundle.filePath("hc-indexd.exe");
        for (const auto& ModulePath : {Heif, Core}) {
            QFile Modified(Bundle.filePath(ModulePath));
            QVERIFY(Modified.open(QIODevice::Append) && Modified.write("x") == 1);
            Modified.close();
            ExtractSupervisor Probe(Settings);
            TagRangeSource Input(Path);
            if (ModulePath == Heif) {
                QCOMPARE(Probe.ExtractTags(Input, "heic", Cancel).failure_, ExtractFailure::Unavailable);
                QVERIFY(Probe.ExtractTags(Input, "flac", Cancel).Ok());
            } else QCOMPARE(Probe.ExtractTags(Input, "flac", Cancel).failure_, ExtractFailure::Unavailable);
        }
    }

    void ContentWorkerToken()
    {
        // 추출 워커의 주 토큰은 부모가 일반 권한·관리자 권한(상승)·SYSTEM 어느 것이든 같은 격리를 가져야 한다:
        // 낮은 무결성, Administrators deny-only(그룹이 있으면), 특권은 SeChangeNotify뿐, restricted SID 없음, 주 토큰.
        QString Error;
        const HANDLE Token = content::detail::CreateSandboxToken(Error);
        QVERIFY2(Token, qPrintable(Error));
        const auto Close = qScopeGuard([&] { CloseHandle(Token); });
        const auto Query = [&](TOKEN_INFORMATION_CLASS Class) {
            DWORD Bytes = 0;
            GetTokenInformation(Token, Class, nullptr, 0, &Bytes);
            std::vector<BYTE> Buffer(std::max<DWORD>(Bytes, sizeof(DWORD)));
            if (!GetTokenInformation(Token, Class, Buffer.data(), DWORD(Buffer.size()), &Bytes)) Buffer.clear();
            return Buffer;
        };
        HANDLE Self = nullptr;
        TOKEN_ELEVATION Parent{};
        DWORD Size = 0;
        QVERIFY(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Self));
        GetTokenInformation(Self, TokenElevation, &Parent, sizeof(Parent), &Size);
        CloseHandle(Self);
        qInfo() << "parent elevated" << bool(Parent.TokenIsElevated);

        const auto Type = Query(TokenType);
        QVERIFY(!Type.empty());
        QCOMPARE(*reinterpret_cast<const TOKEN_TYPE*>(Type.data()), TokenPrimary);

        const auto Integrity = Query(TokenIntegrityLevel);
        QVERIFY(!Integrity.empty());
        const auto* Label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(Integrity.data());
        QCOMPARE(*GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1), DWORD(SECURITY_MANDATORY_LOW_RID));

        BYTE Admin[SECURITY_MAX_SID_SIZE];
        DWORD AdminBytes = sizeof(Admin);
        QVERIFY(CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &AdminBytes));
        const auto Groups = Query(TokenGroups);
        QVERIFY(!Groups.empty());
        const auto* GroupList = reinterpret_cast<const TOKEN_GROUPS*>(Groups.data());
        for (DWORD I = 0; I < GroupList->GroupCount; ++I) {
            if (!EqualSid(GroupList->Groups[I].Sid, Admin)) continue;
            QVERIFY2(GroupList->Groups[I].Attributes & SE_GROUP_USE_FOR_DENY_ONLY, "Administrators must be deny-only");
            QVERIFY(!(GroupList->Groups[I].Attributes & SE_GROUP_ENABLED));
        }

        const auto Privileges = Query(TokenPrivileges);
        QVERIFY(!Privileges.empty());
        const auto* PrivilegeList = reinterpret_cast<const TOKEN_PRIVILEGES*>(Privileges.data());
        LUID ChangeNotify{};
        QVERIFY(LookupPrivilegeValueW(nullptr, SE_CHANGE_NOTIFY_NAME, &ChangeNotify));
        for (DWORD I = 0; I < PrivilegeList->PrivilegeCount; ++I) {
            const auto& Luid = PrivilegeList->Privileges[I].Luid;
            QVERIFY2(Luid.LowPart == ChangeNotify.LowPart && Luid.HighPart == ChangeNotify.HighPart, "only SeChangeNotifyPrivilege may remain");
        }

        const auto Restricted = Query(TokenRestrictedSids);
        QVERIFY(!Restricted.empty());
        QCOMPARE(reinterpret_cast<const TOKEN_GROUPS*>(Restricted.data())->GroupCount, DWORD(0));
    }
}
