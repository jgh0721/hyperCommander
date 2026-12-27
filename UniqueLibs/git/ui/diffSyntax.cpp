#include "stdafx.h"
#include "diffSyntax.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Compare.hpp"
#include "widgets/compareSyntax.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <ILexer.h>
#include <SciLexer.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>
#include <cstring>
#include <memory>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace
    {
        struct Stopped {};

        // Lexilla가 읽는 문서. 글과 줄 시작은 비교 결과가 가진 것을 그대로 본다.
        class Document final : public Scintilla::IDocument
        {
        public:
            Document( const std::string_view Text, const std::vector<std::size_t>& Starts, std::stop_token Stop ) : text_( Text ), starts_( Starts ), states_( Starts.size() + 1 ), stop_( std::move( Stop ) ) { styles_.resize( Text.size() ); }
            std::string styles_;

            int SCI_METHOD Version() const override { return Scintilla::dvRelease4; }
            void SCI_METHOD SetErrorStatus( int ) override {}
            Sci_Position SCI_METHOD Length() const override { return Sci_Position( text_.size() ); }
            void SCI_METHOD GetCharRange( char* Buffer, const Sci_Position At, const Sci_Position Count ) const override
            {
                if( stop_.stop_requested() ) throw Stopped();
                if( At >= 0 && Count > 0 && At + Count <= Length() ) std::memcpy( Buffer, text_.data() + At, size_t( Count ) );
            }
            char SCI_METHOD StyleAt( const Sci_Position At ) const override { return At >= 0 && At < Length() ? styles_[ size_t( At ) ] : 0; }
            Sci_Position SCI_METHOD LineFromPosition( const Sci_Position At ) const override
            {
                return qMax<Sci_Position>( 0, Sci_Position( std::upper_bound( starts_.begin(), starts_.end(), size_t( std::clamp<Sci_Position>( At, 0, Length() ) ) ) - starts_.begin() ) - 1 );
            }
            Sci_Position SCI_METHOD LineStart( const Sci_Position Line ) const override { return Line < 0 ? 0 : Line >= Sci_Position( starts_.size() ) ? Length() : Sci_Position( starts_[ size_t( Line ) ] ); }
            int SCI_METHOD GetLevel( Sci_Position ) const override { return 0x400; }
            int SCI_METHOD SetLevel( Sci_Position, int ) override { return 0x400; }
            int SCI_METHOD GetLineState( const Sci_Position Line ) const override { return Line >= 0 && Line < Sci_Position( states_.size() ) ? states_[ size_t( Line ) ] : 0; }
            int SCI_METHOD SetLineState( const Sci_Position Line, const int State ) override { if( Line >= 0 && Line < Sci_Position( states_.size() ) ) states_[ size_t( Line ) ] = State; return State; }
            void SCI_METHOD StartStyling( const Sci_Position At ) override { at_ = At; }
            bool SCI_METHOD SetStyleFor( const Sci_Position Count, const char Style ) override
            {
                if( Count < 0 || at_ < 0 || at_ + Count > Length() ) return false;
                std::memset( styles_.data() + at_, Style, size_t( Count ) ); at_ += Count; return true;
            }
            bool SCI_METHOD SetStyles( const Sci_Position Count, const char* Styles ) override
            {
                if( Count < 0 || at_ < 0 || at_ + Count > Length() ) return false;
                std::memcpy( styles_.data() + at_, Styles, size_t( Count ) ); at_ += Count; return true;
            }
            void SCI_METHOD DecorationSetCurrentIndicator( int ) override {}
            void SCI_METHOD DecorationFillRange( Sci_Position, int, Sci_Position ) override {}
            void SCI_METHOD ChangeLexerState( Sci_Position, Sci_Position ) override {}
            int SCI_METHOD CodePage() const override { return 65001; }
            bool SCI_METHOD IsDBCSLeadByte( char ) const override { return false; }
            const char* SCI_METHOD BufferPointer() override { return text_.data(); }
            int SCI_METHOD GetLineIndentation( const Sci_Position Line ) override
            {
                int Width = 0;
                for( auto At = LineStart( Line ); At < Length(); ++At ) { const char Letter = text_[ size_t( At ) ]; if( Letter == ' ' ) ++Width; else if( Letter == '\t' ) Width = ( Width / 8 + 1 ) * 8; else break; }
                return Width;
            }
            Sci_Position SCI_METHOD LineEnd( const Sci_Position Line ) const override { const auto End = LineStart( Line + 1 ); return End > LineStart( Line ) && text_[ size_t( End - 1 ) ] == '\n' ? End - 1 : End; }
            Sci_Position SCI_METHOD GetRelativePosition( Sci_Position Start, Sci_Position Offset ) const override
            {
                for( ; Offset < 0; ++Offset ) { if( Start <= 0 ) return -1; --Start; while( Start > 0 && ( uchar( text_[ size_t( Start ) ] ) & 0xc0 ) == 0x80 ) --Start; }
                for( ; Offset > 0; --Offset ) { if( Start >= Length() ) return -1; Sci_Position Width = 1; GetCharacterAndWidth( Start, &Width ); Start += Width; }
                return Start;
            }
            int SCI_METHOD GetCharacterAndWidth( const Sci_Position At, Sci_Position* Width ) const override
            {
                if( Width ) *Width = 1;
                if( At < 0 || At >= Length() ) return 0;
                const auto First = uchar( text_[ size_t( At ) ] );
                const int Size = First < 0x80 ? 1 : First < 0xe0 ? 2 : First < 0xf0 ? 3 : 4;
                if( Width ) *Width = Size;
                if( Size == 1 ) return First;
                int Code = First & ( 0x7f >> Size );
                for( int Next = 1; Next < Size && At + Next < Length(); ++Next ) Code = ( Code << 6 ) | ( uchar( text_[ size_t( At + Next ) ] ) & 0x3f );
                return Code;
            }
        private:
            std::string_view    text_;
            const std::vector<std::size_t>& starts_;
            std::vector<int>    states_;
            std::stop_token     stop_;
            Sci_Position        at_ = 0;
        };

        SyntaxRole roleOf( const int Lexer, const int Style )
        {
            using R = SyntaxRole;
            if( Lexer == SCLEX_CPP ) {
                if( Style & 0x40 ) return R::Inactive;
                switch( Style ) {
                case SCE_C_COMMENT: case SCE_C_COMMENTLINE: case SCE_C_COMMENTDOC: case SCE_C_COMMENTLINEDOC: case SCE_C_COMMENTDOCKEYWORD: case SCE_C_COMMENTDOCKEYWORDERROR:
                case SCE_C_PREPROCESSORCOMMENT: case SCE_C_PREPROCESSORCOMMENTDOC: case SCE_C_TASKMARKER: return R::Comment;
                case SCE_C_WORD: case SCE_C_WORD2: return R::Keyword;
                case SCE_C_STRING: case SCE_C_CHARACTER: case SCE_C_STRINGRAW: case SCE_C_VERBATIM: case SCE_C_STRINGEOL: case SCE_C_ESCAPESEQUENCE: return R::String;
                case SCE_C_NUMBER: case SCE_C_USERLITERAL: return R::Number;
                case SCE_C_PREPROCESSOR: return R::Preprocessor;
                case SCE_C_IDENTIFIER: return R::Function;      // 뒤에 여는 괄호가 있을 때만 남긴다
                }
            }
            else if( Lexer == SCLEX_PYTHON ) {
                switch( Style ) {
                case SCE_P_COMMENTLINE: case SCE_P_COMMENTBLOCK: return R::Comment;
                case SCE_P_WORD: return R::Keyword;
                case SCE_P_WORD2: return R::Type;
                case SCE_P_STRING: case SCE_P_CHARACTER: case SCE_P_TRIPLE: case SCE_P_TRIPLEDOUBLE: case SCE_P_FSTRING: case SCE_P_FCHARACTER: case SCE_P_FTRIPLE: case SCE_P_FTRIPLEDOUBLE: case SCE_P_STRINGEOL: return R::String;
                case SCE_P_NUMBER: return R::Number;
                case SCE_P_DECORATOR: return R::Preprocessor;
                case SCE_P_CLASSNAME: return R::Definition;
                case SCE_P_DEFNAME: case SCE_P_IDENTIFIER: return R::Function;
                }
            }
            else if( Lexer == SCLEX_JSON ) {
                switch( Style ) {
                case SCE_JSON_LINECOMMENT: case SCE_JSON_BLOCKCOMMENT: return R::Comment;
                case SCE_JSON_KEYWORD: case SCE_JSON_LDKEYWORD: return R::Keyword;
                case SCE_JSON_STRING: case SCE_JSON_STRINGEOL: case SCE_JSON_ESCAPESEQUENCE: return R::String;
                case SCE_JSON_NUMBER: return R::Number;
                case SCE_JSON_PROPERTYNAME: return R::Definition;
                }
            }
            else if( Lexer == SCLEX_XML ) {
                switch( Style ) {
                case SCE_H_COMMENT: return R::Comment;
                case SCE_H_DOUBLESTRING: case SCE_H_SINGLESTRING: case SCE_H_CDATA: return R::String;
                case SCE_H_TAG: case SCE_H_TAGEND: return R::Definition;
                }
            }
            return R::None;
        }
    }

    std::string StyleText( const QString& Path, const std::string_view Text, const std::vector<std::size_t>& Starts, std::stop_token Stop )
    {
        if( Text.empty() ) return {};
        const auto& Language = hc::compare::DetectCompareLanguage( Path, QByteArrayView( Text.data(), qMin<qsizetype>( qsizetype( Text.size() ), 256 ) ) );
        if( Language.lexer_ == "null" ) return {};
        const std::unique_ptr<Scintilla::ILexer5, void ( * )( Scintilla::ILexer5* )> Lexer( hc::compare::CreateCompareLexer( Language ), []( Scintilla::ILexer5* Value ) { if( Value ) Value->Release(); } );
        if( !Lexer ) return {};
        Document Source( Text, Starts, Stop );
        try { Lexer->Lex( 0, Sci_Position( Text.size() ), 0, &Source ); }
        catch( const Stopped& ) { return {}; }
        const int Id = Lexer->GetIdentifier();
        auto Result = std::move( Source.styles_ );
        for( auto& Style : Result ) Style = char( roleOf( Id, uchar( Style ) ) );
        // 부르거나 정의하는 이름만 굵게 보인다. 낱말표에 없는 이름 모두를 굵게 하면 읽기 어렵다.
        for( size_t At = 0; At < Result.size(); ) {
            if( Result[ At ] != char( SyntaxRole::Function ) ) { ++At; continue; }
            size_t End = At;
            while( End < Result.size() && Result[ End ] == char( SyntaxRole::Function ) ) ++End;
            size_t Next = End;
            while( Next < Text.size() && Text[ Next ] == ' ' ) ++Next;
            if( Next >= Text.size() || Text[ Next ] != '(' ) std::fill( Result.begin() + qsizetype( At ), Result.begin() + qsizetype( End ), char( SyntaxRole::None ) );
            At = End;
        }
        return Result;
    }

    QColor SyntaxColor( const SyntaxRole Role, const bool Dark )
    {
        // 색 값은 HyperCompare의 것이고 어느 역할에 쓰는지만 시안을 따른다: 예약어는 자주색, 숫자는 보라색.
        const auto Name = [Role]() -> const char* {
            switch( Role ) {
            case SyntaxRole::Comment: return "syntaxComment";
            case SyntaxRole::Keyword: case SyntaxRole::Preprocessor: return "syntaxPreprocessor";
            case SyntaxRole::Type: return "syntaxType";
            case SyntaxRole::String: return "syntaxString";
            case SyntaxRole::Number: return "syntaxKeyword";
            case SyntaxRole::Definition: return "syntaxDefinition";
            case SyntaxRole::Inactive: return "syntaxInactive";
            default: return nullptr;
            }
        }();
        return Name ? hc::defaults::compare::SyntaxColor( QLatin1String( Name ), Dark ) : QColor();
    }
}
