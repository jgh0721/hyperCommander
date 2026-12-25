#pragma once

namespace hc::remote::find
{
// "fs.find" 요청의 두 쪽이 함께 쓰는 값. 요청 모양은 UniqueLibs/remote/peer/find/find.hpp 에 적어 두었다.
enum Flag { ShowHidden = 1, CaseSensitive = 2, RegularExpression = 4, Recursive = 8 };
enum Reason { Whole, Count, Time };
enum Marker { Editor = 1, MultiRoot = 2 };
constexpr int NameLimit = 1000, LineLimit = 10000;
}
