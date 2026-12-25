#pragma once

#include "panelLocation.hpp"

// 즐겨찾기는 원래 ID를 보관하고, 읽거나 편집할 때만 현재 연결 이름을 붙인다.
namespace hc::remote::panel
{
    // 등록에서 지운 연결이나 PC를 가리키는 즐겨찾기.
    inline bool FavoriteMissing(const QString &PathText, const QJsonObject &Profiles)
    {
        const auto Key = PathText.section('/', 2, 2);
        return IsPeer(PathText) ? PcName(Key).isEmpty() : IsRemote(PathText) && Profile(Profiles, Key).isEmpty();
    }
    inline QString FavoriteLabel(const QString &PathText, const QJsonObject &Profiles)
    {
        if (!IsRemote(PathText))
            return QDir::toNativeSeparators(PathText);
        const auto At = ParsePath(PathText);
        return At ? Label(*At, Profiles, true) : PathText;
    }

    inline QString FavoriteCommand(const QString &Command, const QJsonObject &Profiles)
    {
        if (Command.startsWith("cd ", Qt::CaseInsensitive) && IsRemote(Command.mid(3)))
            return Command.left(3) + FavoriteLabel(Command.mid(3), Profiles);
        return Command;
    }

    // 같은 표시 이름을 가진 연결이 많아도 선택했던 ID는 변경하지 않는다.
    inline QString FavoritePath(QString Text, const QString &Original, const QJsonObject &Profiles)
    {
        if (Text == FavoriteLabel(Original, Profiles))
            return Original;
        if (const auto At = PcPath(Text, IsPeer(Original) ? Original.section('/', 2, 2) : QString()))
            return Path(*At);
        const auto Matches = Aliases(Text, Profiles);
        if (!Matches.isEmpty()) {
            const auto Old = Original.section('/', 2, 2);
            const auto Key = Matches.contains(Old) ? Old : Matches.size() == 1 ? Matches.firstKey() : QString{};
            if (Key.isEmpty()) return Text;
            Text = "sftp://" + Key + Text.mid(Text.indexOf(":/") + 1);
        }
        if (!IsRemote(Text)) return Text;
        const auto Item = Profile(Profiles, Text.section('/', 2, 2));
        if (const auto At = ParsePath(Text, Charset(Item)))
            return Path(*At);
        return Text;
    }
} // namespace hc::remote::panel
