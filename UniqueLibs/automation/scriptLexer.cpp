#include "stdafx.h"
#include "scriptLexer.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <LexerModule.h>
#include <QLoggingCategory>
#include <cstring>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcScriptLexer,"hc.script.lexer")

// Reference LexLua.cxx directly. Pulling Lexilla.cxx's catalogue from
// hc_lexilla would also pull every other lexer from the static archive.
extern const Lexilla::LexerModule lmLua;

Scintilla::ILexer5* LEXILLA_CALL CreateLexer(const char* Name)
{
    return Name && std::strcmp(Name,"lua")==0 ? lmLua.Create() : nullptr;
}

int LEXILLA_CALL GetLexerCount() { return 1; }

void LEXILLA_CALL GetLexerName(unsigned int Index, char* Name, int Capacity)
{
    if (!Name || Capacity<1) return;
    if (!Index && Capacity>=4) std::memcpy(Name,"lua",4);
    else Name[0]=0;
}
