#pragma once

#include <QJsonObject>

namespace hc::document {

// A preset stores its identity, so switching themes keeps the corresponding light/dark strengths.
// Custom values retain both strengths until the user explicitly edits the slider.
struct CurrentLineStyle
{
    enum Fill { NoFill, Alternate, Neutral, Accent, EqualLuminance };
    enum Shape { Row, Fade, Capsule };
    enum Edge { NoEdge, Rules, Frame, Underline };
    enum Margin { None, Foreground, Highlight };
    enum Inactive { Muted, Keep, Hide };
    static constexpr int Custom = 13;

    bool enabled_ = true;
    int preset_ = Custom;
    int fill_ = Accent, shape_ = Fade, edge_ = Rules;
    double fillLight_ = 5, fillDark_ = 5;
    int edgeLight_ = 46, edgeDark_ = 46;
    bool separator_ = false;
    int bar_ = 2, gutter_ = Highlight, number_ = Highlight;
    int inactive_ = Muted;
    bool ruler_ = false;

    static CurrentLineStyle Preset(int Index)
    {
        CurrentLineStyle S;
        if (Index < 0 || Index >= Custom) return S;
        // Keep saved preset IDs independent of the factory custom style.
        S.preset_ = Index;
        S.fill_ = NoFill;
        S.shape_ = Row;
        S.bar_ = 0;
        S.edgeLight_ = 40;
        if (Index == 0) return S;
        S.gutter_ = S.number_ = None;
        S.edge_ = NoEdge;
        switch (Index) {
        case 1: S.fill_ = Neutral; S.fillDark_ = 4.5; break;
        case 2: S.fill_ = EqualLuminance; break;
        case 3: S.shape_ = Fade; S.fill_ = Accent; S.fillLight_ = 10; S.fillDark_ = 16; break;
        case 4: S.edge_ = Frame; S.edgeLight_ = 45; S.edgeDark_ = 50; break;
        case 5: S.edge_ = Frame; S.edgeLight_ = 32; S.edgeDark_ = 40; S.fill_ = Alternate; break;
        case 6: S.edge_ = Underline; S.edgeLight_ = 55; S.edgeDark_ = 60; break;
        case 7: S.edge_ = Rules; S.edgeLight_ = 38; S.edgeDark_ = 45; break;
        case 8:
            S.shape_ = Capsule; S.fill_ = Accent; S.fillLight_ = 6; S.fillDark_ = 12;
            S.edge_ = Frame; S.edgeLight_ = 30; S.edgeDark_ = 38;
            break;
        case 9: S.fill_ = Alternate; S.bar_ = 3; break;
        case 10: S.fill_ = Alternate; S.gutter_ = S.number_ = Foreground; break;
        case 11: S.gutter_ = S.number_ = Highlight; break;
        case 12: S.ruler_ = true; break;
        }
        return S;
    }

    static CurrentLineStyle FromText(const QJsonObject& Text)
    {
        const auto Data = Text["currentLineStyle"].toObject();
        auto Result = Load(Data);
        // Older profiles have a single flag. An explicit value on the new page always wins.
        Result.enabled_ = Data["enabled"].toBool(Text["highlightCurrentLine"].toBool(true));
        return Result;
    }

    static CurrentLineStyle Load(const QJsonObject& Data)
    {
        const int Index = Data["preset"].toInt(Custom);
        if (Index != Custom) return Preset(Index);
        CurrentLineStyle S;
        S.preset_ = Custom;
        S.fill_ = qBound(0, Data["fill"].toInt(S.fill_), int(EqualLuminance));
        S.shape_ = qBound(0, Data["shape"].toInt(S.shape_), int(Capsule));
        S.edge_ = qBound(0, Data["edge"].toInt(Rules), int(Underline));
        S.fillLight_ = qBound(1., Data["fillLight"].toDouble(5), 20.);
        S.fillDark_ = qBound(1., Data["fillDark"].toDouble(5), 20.);
        S.edgeLight_ = qBound(10, Data["edgeLight"].toInt(S.edgeLight_), 100);
        S.edgeDark_ = qBound(10, Data["edgeDark"].toInt(46), 100);
        S.separator_ = Data["separator"].toBool();
        S.bar_ = Data["bar"].toInt(S.bar_);
        if (S.bar_ < 2 || S.bar_ > 4) S.bar_ = 0;
        S.gutter_ = qBound(0, Data["gutter"].toInt(Highlight), int(Highlight));
        S.number_ = qBound(0, Data["number"].toInt(Highlight), int(Highlight));
        S.inactive_ = qBound(0, Data["inactive"].toInt(), int(Hide));
        S.ruler_ = Data["ruler"].toBool();
        return S;
    }

    QJsonObject Save() const
    {
        if (preset_ != Custom) return {{"enabled", enabled_}, {"preset", preset_}};
        return {{"enabled", enabled_}, {"preset", preset_}, {"fill", fill_}, {"shape", shape_}, {"edge", edge_},
                {"fillLight", fillLight_}, {"fillDark", fillDark_}, {"edgeLight", edgeLight_},
                {"edgeDark", edgeDark_}, {"separator", separator_}, {"bar", bar_},
                {"gutter", gutter_}, {"number", number_}, {"inactive", inactive_}, {"ruler", ruler_}};
    }
};

}
