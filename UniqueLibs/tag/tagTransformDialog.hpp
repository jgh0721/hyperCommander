#pragma once

namespace hc::tag
{
    class TagView;
    class TagTransformDialog
    {
    public:
        static void Run(TagView* View,int Action);
        static bool Confirm(TagView* View);
    };
}
