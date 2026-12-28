#include "stdafx.h"
#include "tstTagUi.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/productFont.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "UniqueLibs/tag/tagForm.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"
#include <fmstyle/ThemeManager.h>
#include <QtTest>
#include <QLineEdit>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTstTagUi, "hc.tag.tstTagUi")

using namespace hc;
using namespace hc::tag;

void TagUiTests::fields()
{
    const Values Names{{QString("A; B")},{QString("C\\D")}};
    QVERIFY(ParseField("tag.artist",FieldText("tag.artist",Names))==Names);
    QVERIFY(!ParseField("tag.title",{}));
    QVERIFY(!ParseField("tag.rating","6"));
    QVERIFY(!ParseField("tag.photo.gps","92,10"));
    QVERIFY(!ParseField("tag.duration","1000"));
    QVERIFY(ParseField("tag.photo.taken","2023-01-02T10:00:00"));
    QVERIFY(!Supports("some.webm","tag.title"));
    QVERIFY(Supports("some.mov","tag.video.season"));
    QVERIFY(!Supports("some.jpg","tag.artwork"));
    QVERIFY(!Supports("some.jpg","tag.raw.mediainfo.File"));
    QVERIFY(!RawIssue("flac",UserKey("vorbis","A=B")).isEmpty());
    QVERIFY(!RawIssue("mp4",UserKey("mp4","----:bad")).isEmpty());
    QVERIFY(!RawIssue("jpg",UserKey("exif","Image.Make\n-override")).isEmpty());
    QVERIFY(RawAlias(RawId(UserKey(RawScheme("mp3"),"TPE1")),"tag.artist"));
    QVERIFY(RawAlias(RawId({"mp4",{},"©ART"}),"tag.artist"));
}

void TagUiTests::pendingLyrics()
{
    TagGridModel Model;
    Model.Load({"D:/test/a.one.mp3","D:/test/b.mp3"},{});
    Model.Row(0).pendingLrc_="[00:01] one";
    QVERIFY(Model.Dirty());
    QCOMPARE(Model.Row(0).LrcPath(),QString("D:/test/a.one.lrc"));
    QVERIFY(Model.Row(0).Changes().changes_.isEmpty());
    QVERIFY(Model.index(0,0).data(Qt::ForegroundRole).isValid());
    Model.Publish({Model.Row(1)},true);
    QCOMPARE(Model.MissingCount(),1);
    QVERIFY(!Model.Row(0).Dirty() && Model.Row(1).missing_);
    Model.Publish({TagRow{"D:/test/a.one.mp3","a.one.mp3","mp3",Kind::Audio}},true);
    QCOMPARE(Model.MissingCount(),0);
    QCOMPARE(Model.Row(0).pendingLrc_,QString("[00:01] one"));
    Model.Renamed({{"D:/test/a.one.mp3","D:/test/c.mp3"}});
    QCOMPARE(Model.Row(0).LrcPath(),QString("D:/test/c.lrc"));
    Model.Revert();
    QVERIFY(!Model.Dirty() && Model.Row(0).pendingLrc_.isEmpty());
}

void TagUiTests::multiple()
{
    TagGridModel Model;
    Model.Load({"a.mp3","b.flac","c.txt"},{});
    QCOMPARE(Model.rowCount(),3);
    QCOMPARE(Model.Targets({0,1,2}),QList<int>({0,1}));
    for (int I=0;I<2;++I) {
        auto& R=Model.Row(I);
        R.original_.state_=meta::ReadState::Hit;
        R.detailed_=true;
        R.original_.fields_["tag.artist"]={{QString("Artist%1").arg(I)}};
        R.original_.fields_["tag.album"]={{QString("Common")}};
    }
    Model.Row(0).original_.fields_["tag.track"]={{qint64(10)}};
    Model.Row(1).original_.fields_["tag.track"]={{qint64(2)}};
    const auto Track=int(Model.Keys().indexOf("tag.track"));
    Model.Order(Track,false);
    QCOMPARE(Model.index(1,Track).data(TagGridModel::SortRole).toInt(),0);
    Model.Row(1).original_.fields_.remove("tag.track");
    Model.Order(Track,true);
    QVERIFY(Model.index(0,Track).data(TagGridModel::SortRole).toInt()>Model.index(1,Track).data(TagGridModel::SortRole).toInt());
    TagForm Form(&Model);
    Form.Bind({0,1});
    auto* Artist=Form.findChild<QLineEdit*>("tag.artist");
    QVERIFY(Artist && Artist->text().isEmpty() && !Artist->placeholderText().isEmpty());
    auto* Album=Form.findChild<QLineEdit*>("tag.album");
    QVERIFY(Album && Album->text()=="Common");
    const auto Cell=Model.index(0,int(Model.Keys().indexOf("tag.artist")));
    QVERIFY(!Cell.data(Qt::BackgroundRole).isValid());
    auto& Theme=fm::style::ThemeManager::instance();
    const int Original=Theme.uiFontPx(), Height=Artist->height();
    Theme.setUiFontPx(24);
    QVERIFY(Artist->height()>Height && Artist->font().italic());
    Model.SetListFont(QApplication::font(),19,{});
    QCOMPARE(Model.index(0,Track).data(Qt::FontRole).value<QFont>().pointSizeF(),19*0.75);
    const theme::AreaFonts Custom(QJsonObject{
        {"areas",QJsonObject{{"otherColumns","custom"}}},
        {"otherColumns",QJsonObject{{"family","Consolas"},{"pixelSize",17}}}});
    Model.SetListFont(Custom.list_,Custom.otherPx_,Custom.otherFamily_);
    QCOMPARE(Model.index(0,0).data(Qt::FontRole).value<QFont>(),Custom.list_);
    const auto ValueFont=Cell.data(Qt::FontRole).value<QFont>();
    QCOMPARE(ValueFont.family(),QString("Consolas"));
    QCOMPARE(ValueFont.pointSizeF(),17*0.75);
    Model.SetListFont(Custom.list_,19,{});
    QCOMPARE(Cell.data(Qt::FontRole).value<QFont>().family(),Custom.list_.family());
    Theme.setUiFontPx(Original);
    QCOMPARE(Artist->height(),Height);
    QTest::keyClicks(Artist,"One; Two");
    QVERIFY(Cell.data(Qt::BackgroundRole).value<QColor>().isValid());
    QVERIFY(Cell.data(Qt::ForegroundRole).value<QColor>().isValid());
    QVERIFY(!Model.index(0,Track).data(Qt::BackgroundRole).isValid());
    QCOMPARE(Model.Row(0).Changes().changes_.size(),1);
    QCOMPARE(Model.Row(1).Value("tag.artist").size(),2);
    auto& Edited=Model.Row(1);
    Edited.original_.key_.path_=Edited.path_;
    Edited.original_.key_.rev_={123,456,789};
    const auto Snapshot=TagForm::CaptureRow(Edited);
    auto Fresh=Edited;
    Fresh.pending_.clear();
    QVERIFY(TagForm::RestoreRow(Fresh,Snapshot)); QVERIFY(Fresh.pending_==Edited.pending_);
    Fresh.pending_.clear(); ++Fresh.original_.key_.rev_.mtime_;
    QVERIFY(!TagForm::RestoreRow(Fresh,Snapshot)); QVERIFY(!Fresh.Dirty());
    Artist->setCursorPosition(3);
    TagForm Second(&Model); Second.Bind({0,1}); Second.RestoreInput(Form.CaptureInput());
    auto* Again=Second.findChild<QLineEdit*>("tag.artist"); QVERIFY(Again);
    QCOMPARE(Again->text(),Artist->text()); QCOMPARE(Again->cursorPosition(),3);
    Model.Revert();
    QVERIFY(!Model.Dirty());
    QVERIFY(!Cell.data(Qt::BackgroundRole).isValid());
    QVERIFY(Model.Apply({0,1},{{"tag.album",{}}}));
    QVERIFY(Model.Row(1).Changes().changes_.first().values_.isEmpty());
    QCOMPARE(Model.Row(0).Changes().changes_.first().before_.size(),1);
}
QTEST_MAIN(TagUiTests)
