#include "stdafx.h"
#include "test.hpp"
#include "wire/protocol.hpp"
#include "path/location.hpp"
using namespace hc::remote;
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    if (App.arguments().last() == "unit")
    {
        CHECK(Encode({{1, "a"}, {2, true}}).toHex() == "a201616102f5");
        CHECK(Encode({{2, true}, {1, "a"}}).toHex() == "a201616102f5");
        CHECK(Decode(QByteArray::fromHex("a201616102f5")));
        for (auto S : {"a10161ff", "bf01f5ff", "a201010102", "a202010101", "a1011801", "a101f90000", "a101c101",
                       "a1015f4101ff", "a000", "a101818181818181818100"})
            CHECK(!Decode(QByteArray::fromHex(S)));
        QString Root = "sftp://5b110000-0000-4000-8000-000000000002/";
        auto Pc = QString(Root).replace("sftp", "hc");
        CHECK(Parse(Root) && Parse(Pc));
        CHECK(Parse(Root + "%FF.%20"));
        for (auto Bad : {"a//b", "../x", "%2e", "%00", "%2F", "x?y", "a#b", "%2", "%gg", "x\\y", "!/x", "x!/../d"})
            CHECK(!Parse(Root + Bad));
        for (auto Bad : {"srv", "d:/CON.txt", "c:/x.", "D:/a%5cb", "d:/a:b", "d:/NUL", "d:/a%20"})
            CHECK(!Parse(Pc + Bad));
        CHECK(Uri(*Parse(Pc + "d:/한글")) == Pc + "D:/%ED%95%9C%EA%B8%80");
        for (auto Base : {Root, Pc, Pc + "D:/한글", Root + "d.zip!/a"}) {
            auto Folder = *Parse(Base);
            DirectoryNames Names(Folder);
            for (QByteArray Name : {"", ".", "..", "A:", "d:", "NUL", "a/b", "b\\z", ".x", "한글", "%", "!", "\xff"})
                CHECK(Names.Child(Name) == Child(Folder, Name));
        }
        auto S = Root + "%FF/%5C/%2520/a%21.zip" + QString("!/a/b").repeated(8);
        CHECK(Parse(S) && Uri(*Parse(S)) == S && !Parse(S + "!/c"));
        CHECK(Parent(*Child(*Parse(S), "raw")) == Parse(S));
        CHECK(Display(*Parse(Root + "srv/a%20b"), "Host") == "Host › srv › a b");
        CHECK(Display(*Parse(Root + "👩‍💻"), "Host").contains("👩‍💻"));
        CHECK(!NameBytes(u"한", "Latin1"));
        Offer A{"1", "hc", "id", {"session", "a"}, {"session"}};
        auto B = Offer::Parse(*Decode(Encode(A.Fields())));
        CHECK(B);
        B->features_ = {"session", "future"};
        B->frame_ = 1000;
        auto C = Negotiate(A, *B);
        CHECK(C && C->features_.size() == 1 && C->frame_ == 1000);
        B->required_ << "future";
        CHECK(!Negotiate(A, *B));
        return 0;
    }
    Frame F{Kind::Request, 1, 0, 0, Encode({{1, 1}})};
    auto Bytes = Pack(F);
    CHECK(Bytes.toHex() == "48435231000100000003000000000003000000000000000100000000000000000000000000000000a10101");
    for (int I = 1; I < Bytes.size(); ++I)
    {
        Decoder D;
        QList<Frame> Frames;
        CHECK(D.Feed(Bytes.left(I), Frames) && Frames.isEmpty() && !D.Complete());
        CHECK(D.Feed(Bytes.mid(I) + Bytes, Frames) && Frames.size() == 2 && D.Complete());
    }
    for (int I : {5, 7, 8, 11, 12, 13})
    {
        auto Bad = Bytes;
        Bad[I] = char(255);
        Decoder D;
        QList<Frame> Out;
        CHECK(!D.Feed(Bad, Out));
    }
    Decoder D;
    QList<Frame> Out;
    CHECK(D.Feed(Pack({Kind::Data, 1, 1, 0, QByteArray(MaxData, '@')}), Out) && Out.size() == 1);
    CHECK(Pack({Kind::Data, 1, 1, 0, QByteArray(MaxData + 1, '@')}).isEmpty());
    F.body_ = Encode({{1, QByteArray(MaxBody - 7, 'A')}});
    CHECK(F.body_.size() == MaxBody && D.Feed(Pack(F), Out) && Out.size() == 2);
    F.body_ += 'x';
    CHECK(Pack(F).isEmpty());
    return 0;
}
