#pragma once
#include "../storage/storage.hpp"
#include <algorithm>
#include <string_view>

namespace hc::operations
{
    inline bool Sftp(const storage::Locator &At)
    {
        return At.kind_ == storage::LocatorKind::Plugin && At.root_.starts_with("sftp://");
    }
    inline bool RemoteOuter(const storage::Locator &At)
    {
        return (At.kind_ == storage::LocatorKind::Plugin || At.kind_ == storage::LocatorKind::Archive) &&
               (At.root_.starts_with("sftp://") || At.root_.starts_with("hc://"));
    }
    inline bool RemoteFile(const storage::Locator &At)
    {
        return At.kind_ == storage::LocatorKind::Plugin && RemoteOuter(At);
    }
    inline std::string RemoteComponent(std::string_view Bytes)
    {
        constexpr char Hex[] = "0123456789ABCDEF";
        std::string Result;
        for (unsigned char Ch : Bytes)
        {
            if ((Ch >= 'A' && Ch <= 'Z') || (Ch >= 'a' && Ch <= 'z') || (Ch >= '0' && Ch <= '9') || Ch == '-' || Ch == '.' ||
                Ch == '_' || Ch == '~')
                Result += char(Ch);
            else
            {
                Result += '%';
                Result += Hex[Ch >> 4];
                Result += Hex[Ch & 15];
            }
        }
        return Result;
    }
    // The scheduler already treats backslashes as boundaries. Escaped path
    // bytes cannot introduce one. Preserve SFTP case through normalization.
    inline std::string RemoteKey(std::string Path)
    {
        if (Path.ends_with('/'))
            Path.pop_back();
        std::replace(Path.begin(), Path.end(), '/', '\\');
        if (Path.starts_with("hc:"))
            for (auto &C : Path)
                if (C >= 'A' && C <= 'Z')
                    C += 'a' - 'A';
        return Path;
    }
    inline bool WindowsLeaf(std::string_view Name)
    {
        if (Name.empty() || Name.back() == '.' || Name.back() == ' ' || Name.find_first_of("<>:\"/\\|?*") != Name.npos)
            return false;
        std::size_t Units = 0;
        for (unsigned char C : Name)
        {
            if (C < 32)
                return false;
            if ((C & 0xc0) != 0x80)
                Units += C >= 0xf0 ? 2 : 1;
        }
        if (Units > 255)
            return false;
        auto Stem = std::string(Name.substr(0, Name.find('.')));
        while (Stem.ends_with(' '))
            Stem.pop_back();
        for (auto &C : Stem)
            if (C >= 'a' && C <= 'z')
                C -= 'a' - 'A';
        if (Stem == "CON" || Stem == "PRN" || Stem == "AUX" || Stem == "NUL" || Stem == "CONIN$" || Stem == "CONOUT$")
            return false;
        if (Stem.starts_with("COM") || Stem.starts_with("LPT"))
        {
            auto N = Stem.substr(3);
            if ((N.size() == 1 && N[0] >= '0' && N[0] <= '9') || N == "\xc2\xb9" || N == "\xc2\xb2" || N == "\xc2\xb3")
                return false;
        }
        return true;
    }
    // 서버의 파일 이름을 이 PC에서도 쓸 수 있게 바꾼다. 쓸 수 없는 글자만 '_'로 바꾸므로 확장자와 조각 번호는 남는다.
    inline std::string WindowsName(std::string Name)
    {
        for (auto &C : Name)
            if (static_cast<unsigned char>(C) < 32 || std::string_view("<>:\"/\\|?*").find(C) != std::string_view::npos)
                C = '_';
        while (Name.ends_with('.') || Name.ends_with(' '))
            Name.pop_back();
        return WindowsLeaf(Name) ? Name : '_' + Name;
    }
} // namespace hc::operations
