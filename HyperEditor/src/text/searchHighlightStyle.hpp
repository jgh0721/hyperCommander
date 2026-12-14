#pragma once

#include <QColor>
#include <QJsonObject>

class ScintillaQtDirectBackend;

namespace hc::document {
struct SearchHighlightStyle
{
    enum Shape { Both, Fill, Frame, Underline, Hidden };
    enum Indicator { Other = 15, OtherText = 16, ActiveText = 17, Active = 21 };
    int active_ = Both;
    int other_ = Frame;
    QColor activeColor_{0xff, 0xcf, 0x62};
    QColor otherColor_{0x56, 0xd9, 0xce};
    int width_ = 2;
    bool number_ = true;

    static SearchHighlightStyle FromJson(const QJsonObject& Data)
    {
        SearchHighlightStyle Style;
        Style.active_ = qBound(0, Data["active"].toInt(Both), int(Underline));
        Style.other_ = qBound(0, Data["other"].toInt(Frame), int(Hidden));
        Style.width_ = qBound(1, Data["width"].toInt(2), 4);
        Style.number_ = Data["number"].toBool(true);
        const QColor ActiveInk(Data["activeColor"].toString()), OtherInk(Data["otherColor"].toString());
        if (ActiveInk.isValid()) Style.activeColor_ = ActiveInk;
        if (OtherInk.isValid()) Style.otherColor_ = OtherInk;
        return Style;
    }
    QJsonObject Save() const
    {
        return {{"active",active_}, {"other",other_}, {"width",width_}, {"number",number_},
                {"activeColor",activeColor_.name()}, {"otherColor",otherColor_.name()}};
    }
    void Apply(ScintillaQtDirectBackend& Editor) const;
};
}
