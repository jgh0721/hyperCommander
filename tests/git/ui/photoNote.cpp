#include "photoNote.hpp"
#include "gitFixture.hpp"

#include <QDir>
#include <QFile>

namespace hc::test
{
    namespace
    {
        QByteArray blob( const QByteArray& Bytes ) { return "data " + QByteArray::number( Bytes.size() ) + '\n' + Bytes + '\n'; }
        QByteArray person( const char* Role, const QString& Name, const QDateTime& When )
        {
            return QByteArray( Role ) + ' ' + Name.toUtf8() + " <author@example.invalid> " + QByteArray::number( When.toSecsSinceEpoch() ) + " +0900\n";
        }
        QByteArray lines( const int Count, const char* Text )
        {
            QByteArray Result;
            for( int Line = 1; Line <= Count; ++Line ) Result += Text + QByteArray::number( Line ) + '\n';
            return Result;
        }

        // ---- 시안 FileHistory 의 파일. 판마다 줄 수가 시안의 바뀐 줄과 같다.
        QByteArrayList tileHead()
        {
            return { "#pragma once", "#include <QWidget>", "", "/// 사진 한 장을 보이는 칸.", "/// 크기는 논리 픽셀로 정한다.", "", "class QPainter;", "class QResizeEvent;",
                     "", "namespace photo", "{", "}", "", "class TileView : public QWidget", "{", "public:", "    explicit TileView(QWidget* Parent, int Size = 160);", "",
                     "private:", "    int size_ = 160;" };
        }
        QByteArrayList tileRest()
        {
            QByteArrayList Result{ "    bool selected_ = false;", "};", "", "/// 그리기 도우미.", "/// 화면 배율과 관계없다.", "", "enum class Order { Name, Date };", "", "enum class Fit { Cover, Contain };", "", "constexpr int Margin = 4;", "",
                                   "namespace detail", "{", "    int scaled(int Size);", "    int rows(int Height);", "}" };
            return Result;
        }
        QByteArray join( const QByteArrayList& Lines ) { return Lines.join( '\n' ) + '\n'; }

        struct TileVersions { QByteArray first_, moved_, gap_, scaled_; };
        TileVersions tiles()
        {
            // 처음 41줄: 머리 20 + 나머지 17 + 4. 옮기면서 38줄을 더한다.
            auto First = tileHead() + tileRest();
            for( int Line = 1; First.size() < 41; ++Line ) First.append( "/// 배치 규칙 " + QByteArray::number( Line ) + ": 칸은 왼쪽 위부터 차례로 놓고 남는 자리는 비운다." );
            auto Moved = First;
            for( int Line = 1; Moved.size() < 79; ++Line ) Moved.append( Line % 6 ? "int o" + QByteArray::number( Line ) + ";" : QByteArray() );
            // 간격: 5줄을 더하고 1줄을 뺀다.
            auto Gap = Moved;
            Gap[ 20 ] = "    int gap_ = 8;";
            Gap.append( QByteArrayList{ "int gap();", "int gapOf(int);", "void setGap(int);", "// 간격 끝" } );
            // 배율: 시안에 보이는 그대로. 더함 9, 뺌 4.
            auto Scaled = Gap;
            Scaled[ 35 ] = "    int rows(int Height, int TileSize);\n    int columns(int Width, int TileSize);\n    QSize fit(QSize Image, int TileSize);";
            Scaled[ 34 ] = "    int scaled(int Size, qreal Ratio);";
            Scaled[ 19 ] = "    int tileSize_ = 160;\n    qreal ratio_ = 1.0;";
            Scaled[ 16 ] = "    explicit TileView(QWidget* Parent);\n    void SetTileSize(int LogicalSize);\n    int TileSize() const { return tileSize_; }";
            return { join( First ), join( Moved ), join( Gap ), join( Scaled ) };
        }

        // ---- 시안 DiffOnly 의 파일
        QByteArray viewOld( const bool Legacy )
        {
            QByteArray Text = "#include \"view.hpp\"\n\n";
            for( int Line = 3; Line < 118; ++Line ) Text += Line % 8 ? "    // 보기 배치 " + QByteArray::number( Line ) + "\n" : QByteArray( "\n" );
            Text += "void View::loadVisible()\n{\n    auto [First, Last] = visibleRange();\n    for (int R = First; R <= Last; ++R)\n    {\n        legacyLoad(R);\n    }\n}\n\n"
                    "int View::cacheLimit() const\n{\n    return 256;\n}\n\nvoid View::clear()\n{\n    items_.clear();\n    update();\n}\n";
            if( Legacy ) Text += "\nvoid View::a() {}\nvoid View::b() {}\nvoid View::c() {}\nvoid View::d() {}\nvoid View::e() {}\nvoid View::f() {}\n";
            return Text;
        }
        QByteArray pad( QByteArray Text, const int Size )
        {
            // 마지막 줄 길이를 맞춰 크기를 시안과 같게 한다.
            for( int Line = 1; Text.size() < Size - 200; ++Line ) Text += "\n// 배치 도우미 " + QByteArray::number( Line ) + ": 화면에 보이는 칸만 다시 그린다.\n";
            Text += "\n//" + QByteArray( qMax<qsizetype>( 0, Size - Text.size() - 4 ), '-' ) + '\n';
            return Text;
        }
    }

    int Importer::Commit( const QByteArray& Ref, const QString& Subject, const QString& Author, const QDateTime& When, const QList<int>& Parents, const QList<FileChange>& Files )
    {
        const int Mark = ++next_;
        if( Parents.isEmpty() ) stream_ += "reset " + Ref + "\n\n";
        stream_ += "commit " + Ref + "\nmark :" + QByteArray::number( Mark ) + '\n' + person( "author", Author, When ) + person( "committer", Author, When ) + blob( Subject.toUtf8() );
        for( int At = 0; At < Parents.size(); ++At ) stream_ += ( At ? "merge :" : "from :" ) + QByteArray::number( Parents[ At ] ) + '\n';
        for( const auto& File : Files ) {
            if( File.remove_ ) { stream_ += "D " + File.path_ + '\n'; continue; }
            if( !File.from_.isEmpty() ) stream_ += "R " + File.from_ + ' ' + File.path_ + '\n';
            stream_ += "M 100644 inline " + File.path_ + '\n' + blob( File.bytes_ );
        }
        stream_ += '\n';
        return Mark;
    }

    void Importer::Reset( const QByteArray& Ref, const int Mark ) { stream_ += "reset " + Ref + "\nfrom :" + QByteArray::number( Mark ) + "\n\n"; }

    void Importer::Tag( const QByteArray& Name, const int Mark, const QDateTime& When )
    {
        stream_ += "tag " + Name + "\nfrom :" + QByteArray::number( Mark ) + '\n' + person( "tagger", QStringLiteral( "김하늘" ), When ) + blob( Name );
    }

    QHash<int, QByteArray> Importer::Write( const QString& Repository, const QByteArray& Head )
    {
        QDir().mkpath( Repository );
        RunGit( Repository, { "init", "-q" } );
        RunGit( Repository, { "fast-import", "--quiet", "--export-marks=" + QDir( Repository ).filePath( ".git/hc-marks" ) }, stream_ );
        RunGit( Repository, { "symbolic-ref", "HEAD", QString::fromUtf8( Head ) } );
        QFile Marks( QDir( Repository ).filePath( ".git/hc-marks" ) );
        QHash<int, QByteArray> Result;
        if( Marks.open( QIODevice::ReadOnly ) ) for( const auto& Line : Marks.readAll().split( '\n' ) ) if( Line.startsWith( ':' ) ) { const auto Space = Line.indexOf( ' ' ); Result[ Line.mid( 1, Space - 1 ).toInt() ] = Line.mid( Space + 1 ).trimmed(); }
        return Result;
    }

    QDateTime At( const char* Text ) { return QDateTime::fromString( QString::fromLatin1( Text ), QStringLiteral( "yyyy-MM-dd HH:mm" ) ); }

    PhotoNote MakePhotoNote( const QString& Folder )
    {
        const QString Sky = QStringLiteral( "김하늘" ), Park = QStringLiteral( "박지우" ), Lee = QStringLiteral( "이도윤" );
        const auto Tile = tiles();
        Importer In;
        QHash<QString, int> Marks;
        const auto keep = [&]( const char* Board, const int Mark ) { Marks[ QString::fromLatin1( Board ) ] = Mark; return Mark; };

        // 바탕: 전체 커밋이 시안처럼 412개가 되도록 작은 커밋을 앞에 둔다.
        QList<FileChange> Base{ { "CMakeLists.txt", "cmake_minimum_required(VERSION 3.28)\nproject(PhotoNote)\nfile(GLOB Files src/*.cpp)\nadd_executable(PhotoNote ${Files})\ntarget_sources(PhotoNote PRIVATE src/legacy.cpp)\ntarget_sources(PhotoNote PRIVATE src/legacy.hpp)\n" },
            { "README.md", "# PhotoNote\n" }, { "src/legacy.cpp", lines( 612, "void legacy" ) }, { "src/legacy.hpp", lines( 71, "int legacy" ) }, { "src/view.cpp", pad( viewOld( true ), 29880 ) }, { "assets/splash.png", QByteArray( "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16 ) + QByteArray( 400, '\0' ) } };
        // v1.4.0 의 전체 파일 수를 214개로 맞춘다. 뒤에서 더하는 파일은 tileView · infoPanel · 설정 · 표시 파일 하나.
        for( int File = 0; File < 204; ++File ) Base.append( { "assets/icons/icon" + QByteArray::number( File ) + ".svg", "<svg id='" + QByteArray::number( File ) + "'/>\n" } );
        int Last = In.Commit( "refs/heads/main", QStringLiteral( "저장소를 만든다" ), Sky, At( "2026-03-02 09:00" ), {}, Base );
        auto When = At( "2026-03-02 10:00" );
        const auto fill = [&]( const int Count, const QDateTime& Until ) {
            const auto Step = When.secsTo( Until ) / ( Count + 1 );
            for( int Index = 0; Index < Count; ++Index ) {
                When = When.addSecs( Step );
                Last = In.Commit( "refs/heads/main", QStringLiteral( "작업 기록 %1을 정리한다" ).arg( Index + 1 ), Index % 3 ? Sky : Lee, When, { Last }, { { "docs/log.txt", QByteArray::number( When.toSecsSinceEpoch() ) + '\n' } } );
            }
            When = Until;
        };
        fill( 200, At( "2026-07-19 16:00" ) );
        Last = keep( "77d2a5c", In.Commit( "refs/heads/main", QStringLiteral( "격자 보기를 추가한다" ), Sky, At( "2026-07-19 16:20" ), { Last }, { { "src/ui/tile.hpp", Tile.first_ } } ) );
        fill( 100, At( "2026-10-08 10:00" ) );
        Last = keep( "b0c4e17", In.Commit( "refs/heads/main", QStringLiteral( "격자 보기 클래스를 나눈다" ), Sky, At( "2026-10-08 10:44" ), { Last }, { { "src/gridView.hpp", Tile.moved_, false, "src/ui/tile.hpp" } } ) );
        fill( 60, At( "2026-11-25 19:00" ) );
        Last = keep( "2f7ac98", In.Commit( "refs/heads/main", QStringLiteral( "칸 사이 간격을 설정에서 바꾼다" ), Lee, At( "2026-11-25 19:22" ), { Last }, { { "src/gridView.hpp", Tile.gap_ } } ) );
        const int Old = Last;
        fill( 36, At( "2026-12-16 11:00" ) );
        Last = keep( "6de01b4", In.Commit( "refs/heads/main", QStringLiteral( "격자 칸 크기를 화면 배율에 맞춘다" ), Lee, At( "2026-12-16 11:35" ), { Last }, { { "src/gridView.hpp", Tile.scaled_ } } ) );
        Last = keep( "c36d917", In.Commit( "refs/heads/main", QStringLiteral( "사진 정보 창을 추가한다" ), Park, At( "2026-12-17 18:26" ), { Last }, { { "src/infoPanel.cpp", "int info;\n" } } ) );
        Last = keep( "f3b06c9", In.Commit( "refs/heads/main", QStringLiteral( "빠른 넘김에서 빈 칸이 보이는 문제를 고친다" ), Sky, At( "2026-12-18 09:57" ), { Last }, { { "docs/log.txt", "3\n" } } ) );
        Last = keep( "8e5f2a0", In.Commit( "refs/heads/main", QStringLiteral( "설정 화면 글꼴을 맞춘다" ), Lee, At( "2026-12-19 15:08" ), { Last }, { { "docs/log.txt", "4\n" } } ) );
        const int Release = Last = keep( "1b7c3d8", In.Commit( "refs/heads/main", QStringLiteral( "v1.4.0 버전을 확정한다" ), Sky, At( "2026-12-20 14:00" ), { Last }, { { "src/settingsPage.cpp", "int page;\n" }, { "docs/log.txt", "5\n" }, { "README.md", "# PhotoNote 1.4.0\n" } } ) );
        const int Scroll = keep( "d94e8f1", In.Commit( "refs/heads/main", QStringLiteral( "격자 보기 스크롤 위치를 유지한다" ), Lee, At( "2026-12-22 10:12" ), { Release }, { { "docs/log.txt", "6\n" } } ) );
        const int Split = keep( "5a6c104", In.Commit( "refs/heads/feature/decoder", QStringLiteral( "디코더 인터페이스를 나눈다" ), Park, At( "2026-12-22 17:30" ), { Release }, { { "src/decoder/decoder.hpp", "struct Decoder;\n" } } ) );
        const int Heic = keep( "7f2b9ae", In.Commit( "refs/heads/feature/decoder", QStringLiteral( "HEIC 디코더를 추가한다" ), Park, At( "2026-12-23 11:05" ), { Split }, { { "src/decoder/heicDecoder.cpp", "struct Heic;\n" } } ) );
        const int Merge = keep( "e07a3c5", In.Commit( "refs/heads/main", QStringLiteral( "feature/decoder 병합" ), Park, At( "2026-12-23 15:47" ), { Scroll, Heic }, { { "src/decoder/decoder.hpp", "struct Decoder;\n" }, { "src/decoder/heicDecoder.cpp", "struct Heic;\n" } } ) );
        keep( "93d5b60", In.Commit( "refs/remotes/origin/main", QStringLiteral( "README 설치 방법을 고친다" ), Lee, At( "2026-12-24 11:20" ), { Merge }, { { "README.md", "# PhotoNote\n\n설치\n" } } ) );
        auto View = pad( viewOld( true ), 29880 );
        View.replace( "\nvoid View::a() {}\nvoid View::b() {}\nvoid View::c() {}\nvoid View::d() {}\nvoid View::e() {}\nvoid View::f() {}\n", "\nvoid View::g() {}\nvoid View::h() {}\nvoid View::i() {}\n" );
        const int Drop = keep( "b81f0d2", In.Commit( "refs/heads/main", QStringLiteral( "쓰지 않는 레거시 보기 코드를 지운다" ), Sky, At( "2026-12-24 18:10" ), { Merge }, { { "src/legacy.cpp", {}, true }, { "src/legacy.hpp", {}, true }, { "src/view.cpp", View }, { "CMakeLists.txt", "cmake_minimum_required(VERSION 3.28)\nproject(PhotoNote)\nfile(GLOB Files src/*.cpp)\nadd_executable(PhotoNote ${Files})\n" } } ) );
        keep( "4c9e17b", In.Commit( "refs/heads/main", QStringLiteral( "썸네일 캐시 크기 제한을 설정에서 바꾼다" ), Sky, At( "2026-12-26 09:32" ), { Drop }, { { "docs/log.txt", "7\n" } } ) );
        In.Reset( "refs/tags/v1.4.0", Release );
        In.Tag( "v1.3.2", Old, At( "2026-11-28 12:00" ) );
        for( const auto* Name : { "refs/tags/v1.3.1", "refs/tags/v1.3.0", "refs/tags/v1.2.0", "refs/tags/v1.1.0" } ) In.Reset( Name, Marks[ "b0c4e17" ] );

        PhotoNote Result; Result.path_ = Folder;
        const auto Ids = In.Write( Folder );
        for( auto Item = Marks.cbegin(); Item != Marks.cend(); ++Item ) Result.ids_[ Item.key() ] = Ids.value( Item.value() );
        // 지금 파일은 v1.4.0 과 시안처럼 네 군데가 다르다. 전체를 꺼내지 않고 이 파일만 둔다.
        auto Work = viewOld( true );
        Work.replace( "visibleRange();\n", "visibleRange();\n    if (scrollUp_) First = qMax(0, First - Ahead);\n    else Last = qMin(Rows - 1, Last + Ahead);\n\n" );
        Work.replace( "        legacyLoad(R);\n", "        if (cache_.contains(R)) continue;\n        if (pending_.contains(R)) continue;\n        pending_.insert(R);\n        decoder_->request(R, tileSize_);\n" );
        Work.replace( "return 256;", "return settings_.thumbCacheMb();" );
        Work.replace( "items_.clear();\n", "items_.clear();\n    decoder_->cancelAll();\n    pending_.clear();\n" );
        auto Padded = pad( viewOld( true ), 29880 ); Padded.replace( viewOld( true ), Work );
        WriteFile( QDir( Folder ).filePath( "src/view.cpp" ), Padded );
        return Result;
    }
}
