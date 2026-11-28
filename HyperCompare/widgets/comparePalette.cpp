#include "stdafx.h"
#include "comparePalette.hpp"
#include <ScintillaEditBase.h>
#include <SciLexer.h>
#include <fmstyle/ThemeManager.h>
#include <QHash>
#include <cmath>

namespace hc::compare
{
    QList<CompareColorRole> CompareColorRoles()
    {
        QList<CompareColorRole> result;
        const auto add = [&](const char* Id, const char* Label, const char* Group, bool Alpha = false) {
            result.append({QString::fromLatin1(Id), QObject::tr(Label), QObject::tr(Group), Alpha});
        };
        for (const auto& pair : {std::pair{"modified", QT_TRANSLATE_NOOP("QObject", "변경된 줄")}, {"added", QT_TRANSLATE_NOOP("QObject", "추가된 줄")}, {"removed", QT_TRANSLATE_NOOP("QObject", "삭제된 줄")}, {"gap", QT_TRANSLATE_NOOP("QObject", "정렬 빈 줄")}})
        {
            const auto id = QString::fromLatin1(pair.first); const auto label = QObject::tr(pair.second);
            result.append({id + "Bg", label + QObject::tr(" · 배경"), QObject::tr("본문·줄 강조")});
            if (id != "gap") result.append({id + "Fg", label + QObject::tr(" · 글자"), QObject::tr("본문·줄 강조")});
        }
        add("inline", QT_TRANSLATE_NOOP("QObject", "줄 안의 차이"), QT_TRANSLATE_NOOP("QObject", "본문·줄 강조")); add("inlineAlpha", QT_TRANSLATE_NOOP("QObject", "줄 안의 차이 · 불투명도"), QT_TRANSLATE_NOOP("QObject", "본문·줄 강조"), true);
        add("barModified", QT_TRANSLATE_NOOP("QObject", "변경된 줄"), QT_TRANSLATE_NOOP("QObject", "비교막대")); add("barAdded", QT_TRANSLATE_NOOP("QObject", "추가된 줄"), QT_TRANSLATE_NOOP("QObject", "비교막대"));
        add("barRemoved", QT_TRANSLATE_NOOP("QObject", "삭제된 줄"), QT_TRANSLATE_NOOP("QObject", "비교막대")); add("barGap", QT_TRANSLATE_NOOP("QObject", "정렬 빈 줄"), QT_TRANSLATE_NOOP("QObject", "비교막대"));
        add("barTrack", QT_TRANSLATE_NOOP("QObject", "막대 배경"), QT_TRANSLATE_NOOP("QObject", "비교막대")); add("barViewport", QT_TRANSLATE_NOOP("QObject", "현재 화면 테두리"), QT_TRANSLATE_NOOP("QObject", "비교막대")); add("barFocus", QT_TRANSLATE_NOOP("QObject", "포커스 표시"), QT_TRANSLATE_NOOP("QObject", "비교막대"));
        add("conflictBg", QT_TRANSLATE_NOOP("QObject", "미해결 충돌 · 배경"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역")); add("conflictFg", QT_TRANSLATE_NOOP("QObject", "미해결 충돌 · 글자"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역"));
        add("resolvedBg", QT_TRANSLATE_NOOP("QObject", "해결된 블록 · 배경"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역")); add("resolvedFg", QT_TRANSLATE_NOOP("QObject", "해결된 블록 · 글자"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역"));
        add("connector", QT_TRANSLATE_NOOP("QObject", "연결 영역"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역")); add("connectorOutline", QT_TRANSLATE_NOOP("QObject", "연결 테두리"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역"));
        add("connectorAlpha", QT_TRANSLATE_NOOP("QObject", "연결 영역 · 불투명도"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역"), true); add("resolvedAlpha", QT_TRANSLATE_NOOP("QObject", "해결된 연결 · 불투명도"), QT_TRANSLATE_NOOP("QObject", "병합·연결 영역"), true);
        add("syntaxComment", QT_TRANSLATE_NOOP("QObject", "주석"), QT_TRANSLATE_NOOP("QObject", "구문 강조")); add("syntaxKeyword", QT_TRANSLATE_NOOP("QObject", "키워드"), QT_TRANSLATE_NOOP("QObject", "구문 강조")); add("syntaxType", QT_TRANSLATE_NOOP("QObject", "형식·내장 이름"), QT_TRANSLATE_NOOP("QObject", "구문 강조"));
        add("syntaxString", QT_TRANSLATE_NOOP("QObject", "문자열"), QT_TRANSLATE_NOOP("QObject", "구문 강조")); add("syntaxNumber", QT_TRANSLATE_NOOP("QObject", "숫자"), QT_TRANSLATE_NOOP("QObject", "구문 강조")); add("syntaxPreprocessor", QT_TRANSLATE_NOOP("QObject", "전처리·데코레이터"), QT_TRANSLATE_NOOP("QObject", "구문 강조"));
        add("syntaxDefinition", QT_TRANSLATE_NOOP("QObject", "정의 이름·속성 이름"), QT_TRANSLATE_NOOP("QObject", "구문 강조")); add("syntaxInactive", QT_TRANSLATE_NOOP("QObject", "비활성 코드 (#if 0)"), QT_TRANSLATE_NOOP("QObject", "구문 강조"));
        add("background", QT_TRANSLATE_NOOP("QObject", "본문 배경"), QT_TRANSLATE_NOOP("QObject", "고급")); add("foreground", QT_TRANSLATE_NOOP("QObject", "본문 기본 글자"), QT_TRANSLATE_NOOP("QObject", "고급")); add("lineBg", QT_TRANSLATE_NOOP("QObject", "줄 번호 배경"), QT_TRANSLATE_NOOP("QObject", "고급"));
        add("lineFg", QT_TRANSLATE_NOOP("QObject", "줄 번호 글자"), QT_TRANSLATE_NOOP("QObject", "고급")); add("caret", QT_TRANSLATE_NOOP("QObject", "캐럿"), QT_TRANSLATE_NOOP("QObject", "고급")); add("selectionBg", QT_TRANSLATE_NOOP("QObject", "선택 배경"), QT_TRANSLATE_NOOP("QObject", "고급"));
        add("selectionFg", QT_TRANSLATE_NOOP("QObject", "선택 글자"), QT_TRANSLATE_NOOP("QObject", "고급")); add("inactiveSelection", QT_TRANSLATE_NOOP("QObject", "비활성 선택 배경"), QT_TRANSLATE_NOOP("QObject", "고급"));
        add("search", QT_TRANSLATE_NOOP("QObject", "검색 일치 강조"), QT_TRANSLATE_NOOP("QObject", "고급")); add("searchAlpha", QT_TRANSLATE_NOOP("QObject", "검색 일치 · 불투명도"), QT_TRANSLATE_NOOP("QObject", "고급"), true); add("imageBorder", QT_TRANSLATE_NOOP("QObject", "이미지 차이 테두리"), QT_TRANSLATE_NOOP("QObject", "고급"));
        return result;
    }
    bool CompareIsDark() { return fm::style::ThemeManager::instance().colors().isDark(); }
    QColor CompareColor(const QString& Role, bool Dark, const CompareSettings& Settings)
    {
        using namespace fm::style;
        const auto& theme = ThemeManager::instance();
        const auto variant = Dark ? (theme.darkTone() == ThemeManager::DarkTone::Navy ? Variant::Navy : Variant::Dark) : Variant::Light;
        const auto& tokens = theme.colors(variant); const auto& values = Settings.colors_[Dark ? 1 : 0];
        const QStringList bars{"barModified", "barAdded", "barRemoved", "barGap"};
        const auto bar = bars.indexOf(Role);
        if (bar >= 0 && Settings.linked_[Dark ? 1 : 0])
        {
            const QStringList roles{"modified", "added", "removed", "gap"}; const auto role = roles[bar];
            if (values.contains(role + "Fg")) return QColor(values[role + "Fg"].toString());
            if (values.contains(role + "Bg"))
            {
                auto color = QColor(values[role + "Bg"].toString()); const auto track = CompareColor("barTrack", Dark, Settings);
                const auto target = tokens[Token::Fg];
                // A linked line background may be too subtle for a one-pixel bar; blend toward readable foreground.
                for (int i = 0; i < 16 && CompareContrast(color, track) < 3; ++i)
                    color = QColor((color.red() * 3 + target.red()) / 4, (color.green() * 3 + target.green()) / 4, (color.blue() * 3 + target.blue()) / 4);
                return color;
            }
        }
        else if (values.contains(Role)) return QColor(values[Role].toString());
        return hc::defaults::compare::Color<Token>(Role, Dark, tokens);
    }
    int CompareAlpha(const QString& Role, bool Dark, const CompareSettings& Settings)
    {
        const auto value = Settings.colors_[Dark ? 1 : 0][Role]; if (value.isDouble()) return std::clamp(value.toInt(), 0, 255);
        return hc::defaults::compare::Alpha(Role, Dark);
    }
    double CompareContrast(const QColor& Foreground, const QColor& Background)
    {
        const auto luminance = [](const QColor& Color) {
            const auto channel = [](double Value) { return Value <= 0.04045 ? Value / 12.92 : std::pow((Value + 0.055) / 1.055, 2.4); };
            return channel(Color.redF()) * .2126 + channel(Color.greenF()) * .7152 + channel(Color.blueF()) * .0722;
        };
        const auto a = luminance(Foreground), b = luminance(Background); return (std::max(a, b) + .05) / (std::min(a, b) + .05);
    }
    void ClearCompareMarks(ScintillaEditBase* Editor)
    {
        for (int marker = 8; marker <= 12; ++marker) Editor->send(SCI_MARKERDELETEALL, marker);
        const auto old = Editor->send(SCI_GETINDICATORCURRENT);
        for (int indicator = 22; indicator <= 26; ++indicator) { Editor->send(SCI_SETINDICATORCURRENT, indicator); Editor->send(SCI_INDICATORCLEARRANGE, 0, Editor->send(SCI_GETLENGTH)); }
        Editor->send(SCI_SETINDICATORCURRENT, old);
    }
    int CompareEditMarker(std::size_t LeftBegin, std::size_t LeftEnd, std::size_t RightBegin, std::size_t RightEnd)
    { return LeftBegin == LeftEnd ? 9 : RightBegin == RightEnd ? 10 : 8; }
    void ApplyCompareEditorColors(ScintillaEditBase* Editor, bool Dark)
    {
        const auto rgb = [](const QColor& Color) -> sptr_t { return Color.red() | (Color.green() << 8) | (Color.blue() << 16); };
        const auto color = [&](const char* Role) { return rgb(CompareColor(Role, Dark)); };
        // Set all lexer backgrounds without clearing their syntax foreground or recomputing document styles.
        for (int style = 0; style <= STYLE_MAX; ++style) Editor->send(SCI_STYLESETBACK, style, color("background"));
        Editor->send(SCI_STYLESETFORE, STYLE_DEFAULT, color("foreground")); Editor->send(SCI_STYLESETFORE, 0, color("foreground"));
        Editor->send(SCI_STYLESETBACK, STYLE_LINENUMBER, color("lineBg")); Editor->send(SCI_STYLESETFORE, STYLE_LINENUMBER, color("lineFg"));
        Editor->send(SCI_SETCARETFORE, color("caret"));
        // Reserved padding style consumed only by our generated Scintilla padding patch.
        Editor->send(SCI_STYLESETBACK, 255, color("gapBg"));
        for (const auto element : {SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_ADDITIONAL_TEXT, SC_ELEMENT_SELECTION_INACTIVE_TEXT, SC_ELEMENT_SELECTION_INACTIVE_ADDITIONAL_TEXT})
            Editor->send(SCI_SETELEMENTCOLOUR, element, color("selectionFg") | 0xff000000u);
        for (const auto element : {SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_ADDITIONAL_BACK}) Editor->send(SCI_SETELEMENTCOLOUR, element, color("selectionBg") | 0xff000000u);
        for (const auto element : {SC_ELEMENT_SELECTION_INACTIVE_BACK, SC_ELEMENT_SELECTION_INACTIVE_ADDITIONAL_BACK}) Editor->send(SCI_SETELEMENTCOLOUR, element, color("inactiveSelection") | 0xff000000u);
        const QStringList roles{"modified", "added", "removed", "conflict", "resolved"};
        const auto old = Editor->send(SCI_GETINDICATORCURRENT), oldValue = Editor->send(SCI_GETINDICATORVALUE);
        Editor->send(SCI_SETINDICATORVALUE, 1);
        for (int i = 0; i < roles.size(); ++i)
        {
            Editor->send(SCI_MARKERDEFINE, 8 + i, SC_MARK_BACKGROUND); Editor->send(SCI_MARKERSETBACK, 8 + i, rgb(CompareColor(roles[i] + "Bg", Dark)));
            Editor->send(SCI_SETINDICATORCURRENT, 22 + i); Editor->send(SCI_INDICATORCLEARRANGE, 0, Editor->send(SCI_GETLENGTH));
            if (!ActiveCompareSettings().colors_[Dark ? 1 : 0].contains(roles[i] + "Fg")) continue;
            Editor->send(SCI_INDICSETSTYLE, 22 + i, INDIC_TEXTFORE); Editor->send(SCI_INDICSETFORE, 22 + i, rgb(CompareColor(roles[i] + "Fg", Dark)));
            for (auto line = Editor->send(SCI_MARKERNEXT, 0, 1 << (8 + i)); line >= 0; line = Editor->send(SCI_MARKERNEXT, line + 1, 1 << (8 + i)))
            {
                const auto begin = Editor->send(SCI_POSITIONFROMLINE, line), end = Editor->send(SCI_GETLINEENDPOSITION, line);
                if (end > begin) Editor->send(SCI_INDICATORFILLRANGE, begin, end - begin);
            }
        }
        Editor->send(SCI_SETINDICATORCURRENT, old); Editor->send(SCI_SETINDICATORVALUE, oldValue);
    }
    QString CompareSyntaxRoleId(SyntaxRole Role)
    {
        static const char* ids[]{"syntaxComment", "syntaxKeyword", "syntaxType", "syntaxString", "syntaxNumber", "syntaxPreprocessor", "syntaxDefinition", "syntaxInactive"};
        return QString::fromLatin1(ids[int(Role)]);
    }
    const std::vector<std::pair<int, SyntaxRole>>& CompareSyntaxStyles(int LexerId)
    {
        using R = SyntaxRole;
        static const std::vector<std::pair<int, SyntaxRole>> cpp{
            {SCE_C_COMMENT, R::Comment}, {SCE_C_COMMENTLINE, R::Comment}, {SCE_C_COMMENTDOC, R::Comment}, {SCE_C_COMMENTLINEDOC, R::Comment},
            {SCE_C_COMMENTDOCKEYWORD, R::Comment}, {SCE_C_COMMENTDOCKEYWORDERROR, R::Comment}, {SCE_C_PREPROCESSORCOMMENT, R::Comment},
            {SCE_C_PREPROCESSORCOMMENTDOC, R::Comment}, {SCE_C_TASKMARKER, R::Comment}, {SCE_C_WORD, R::Keyword}, {SCE_C_WORD2, R::Type},
            {SCE_C_STRING, R::String}, {SCE_C_CHARACTER, R::String}, {SCE_C_STRINGRAW, R::String}, {SCE_C_VERBATIM, R::String},
            {SCE_C_STRINGEOL, R::String}, {SCE_C_ESCAPESEQUENCE, R::String}, {SCE_C_NUMBER, R::Number}, {SCE_C_USERLITERAL, R::Number},
            {SCE_C_PREPROCESSOR, R::Preprocessor}};
        static const std::vector<std::pair<int, SyntaxRole>> python{
            {SCE_P_COMMENTLINE, R::Comment}, {SCE_P_COMMENTBLOCK, R::Comment}, {SCE_P_WORD, R::Keyword}, {SCE_P_WORD2, R::Type},
            {SCE_P_STRING, R::String}, {SCE_P_CHARACTER, R::String}, {SCE_P_TRIPLE, R::String}, {SCE_P_TRIPLEDOUBLE, R::String},
            {SCE_P_FSTRING, R::String}, {SCE_P_FCHARACTER, R::String}, {SCE_P_FTRIPLE, R::String}, {SCE_P_FTRIPLEDOUBLE, R::String},
            {SCE_P_STRINGEOL, R::String}, {SCE_P_NUMBER, R::Number}, {SCE_P_DECORATOR, R::Preprocessor},
            {SCE_P_CLASSNAME, R::Definition}, {SCE_P_DEFNAME, R::Definition}};
        static const std::vector<std::pair<int, SyntaxRole>> json{
            {SCE_JSON_LINECOMMENT, R::Comment}, {SCE_JSON_BLOCKCOMMENT, R::Comment}, {SCE_JSON_KEYWORD, R::Keyword}, {SCE_JSON_LDKEYWORD, R::Keyword},
            {SCE_JSON_STRING, R::String}, {SCE_JSON_STRINGEOL, R::String}, {SCE_JSON_ESCAPESEQUENCE, R::String}, {SCE_JSON_NUMBER, R::Number},
            {SCE_JSON_PROPERTYNAME, R::Definition}};
        static const std::vector<std::pair<int, SyntaxRole>> xml{
            {SCE_H_COMMENT, R::Comment}, {SCE_H_DOUBLESTRING, R::String}, {SCE_H_SINGLESTRING, R::String}, {SCE_H_CDATA, R::String},
            {SCE_H_TAG, R::Definition}, {SCE_H_TAGEND, R::Definition}};
        static const std::vector<std::pair<int, SyntaxRole>> none;
        return LexerId == SCLEX_CPP ? cpp : LexerId == SCLEX_PYTHON ? python : LexerId == SCLEX_JSON ? json : LexerId == SCLEX_XML ? xml : none;
    }
    void ApplyCompareSyntaxColors(ScintillaEditBase* Editor, int LexerId, bool Dark)
    {
        const auto rgb = [](const QColor& Color) -> sptr_t { return Color.red() | (Color.green() << 8) | (Color.blue() << 16); };
        for (const auto& [style, role] : CompareSyntaxStyles(LexerId)) Editor->send(SCI_STYLESETFORE, style, rgb(CompareColor(CompareSyntaxRoleId(role), Dark)));
        // LexCPP marks code excluded by #if with style | 0x40 when it tracks the preprocessor.
        if (LexerId == SCLEX_CPP)
            for (int style = SCE_C_DEFAULT; style <= SCE_C_ESCAPESEQUENCE; ++style) Editor->send(SCI_STYLESETFORE, style | 0x40, rgb(CompareColor("syntaxInactive", Dark)));
    }
}
