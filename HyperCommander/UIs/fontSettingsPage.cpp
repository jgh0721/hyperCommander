#include "stdafx.h"
#include "fontSettingsPage.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/productFont.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/Label.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFontComboBox>
#include <QLoggingCategory>
#include <QPainter>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcFontSettings, "hc.settings.fonts")

namespace hc::ui {
namespace {
using Label = fm::ui::Label;
using Token = fm::style::Token;

QString pxText(int Px, bool Bold = false)
{
    return (Bold ? QObject::tr("%1 px 굵게") : QObject::tr("%1 px")).arg(Px);
}

void searchable(QWidget* Target, const QString& Title, QStringList Aliases)
{
    Aliases.prepend("font");
    Target->setAccessibleName(Title);
    Target->setProperty("hc.settings.aliases", Aliases);
}

Label* note(const QString& Text, Label::TextRole Role = Label::Help)
{
    auto* Result = new Label(Text, Role);
    // 초안 미리보기의 값과 부연 설명이 각기 독립적인 검색 결과가 되지 않게 한다.
    Result->setProperty("hc.settings.skipIndex", true);
    return Result;
}

QWidget* caption(const QString& Title, const QString& Hint)
{
    auto* Box = new QWidget;
    auto* Rows = new QVBoxLayout(Box);
    Rows->setContentsMargins(0, 0, 0, 0);
    Rows->setSpacing(1);
    Rows->addWidget(note(Title, Label::SectionTitle));
    Rows->addWidget(note(Hint));
    return Box;
}

QGridLayout* card(QVBoxLayout* Rows, const QString& Name)
{
    auto* Box = new QGroupBox(Name);
    auto* Grid = new QGridLayout(Box);
    Grid->setContentsMargins(14, 12, 14, 14);
    Grid->setHorizontalSpacing(12);
    Grid->setVerticalSpacing(8);
    Grid->setColumnStretch(0, 4);
    Grid->setColumnStretch(2, 3);
    Rows->addWidget(Box);
    return Grid;
}

class InheritedValue final : public QLabel
{
public:
    InheritedValue()
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setContentsMargins(8, 5, 8, 5);
        setProperty("hc.settings.skipIndex", true);
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        Painter.setPen(QPen(Colors[Token::Grid], 1, Qt::DashLine));
        Painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 4, 4);
        Painter.setPen(Colors[Token::Fg3]);
        Painter.drawText(contentsRect(), Qt::AlignVCenter | Qt::AlignLeft,
            fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
    }
};
}

// 미리보기는 전역 테마의 색만 빌린다. 이미 초안 비율을 곱했으므로 정확 크기 도우미를 쓴다.
class FontPreview final : public QWidget
{
public:
    FontPreview()
    {
        setObjectName("hc.settings.fontPreview");
        searchable(this, tr("미리보기"), {"preview"});
    }
    void SetDraft(const theme::AreaFonts& Fonts, const QFont& Mono)
    {
        const auto Role = [&](int Px) {
            return fm::style::pixelFontExact(Fonts.screen_, Px * theme::DisplayFontPx(Fonts.screen_) / 15.0);
        };
        rows_.clear();
        const auto Add = [&](const QFont& Font, Token Background, int Minimum, int Pad, const QStringList& Text) {
            rows_.append(Row{Font, Background, qMax(Minimum, QFontMetrics(Font).height() + Pad), Text});
        };
        Add(Fonts.menu_, Token::Surface, 26, 4, {tr("파일(F)     편집(E)     선택(S)     보기(V)     명령(C)     탭(T)     도구(U)     설정(O)")});
        Add(Role(12), Token::Head, 32, 10, {tr("Music - BGM      Screenshots      HyperCommander")});
        Add(Role(13), Token::Surface, 28, 8, {tr("E: › Clouds › QSync › Music › Music - BGM")});
        Add(Fonts.header_, Token::Head, 28, 4, {tr("이름"), tr("크기"), tr("수정한 날짜")});
        QFont Other = Fonts.list_;
        if (!Fonts.otherFamily_.isEmpty()) Other.setFamily(Fonts.otherFamily_);
        other_ = fm::style::pixelFontExact(Other, Fonts.otherPx_);
        Add(Fonts.list_, Token::Sel, 26, 5, {tr("01 - Opening.flac"), tr("24.1 MB"), tr("2026-09-27 21:14")});
        Add(Fonts.list_, Token::Surface, 26, 5, {tr("02 - 음양사의 호랑이 아내.flac"), tr("31.8 MB"), tr("2026-09-27 21:14")});
        Add(Fonts.list_, Token::Alt, 26, 5, {tr("cover.jpg"), tr("812 KB"), tr("2026-09-27 21:15")});
        Add(Role(12), Token::Head, 26, 6, {tr("파일 3개 · 56.7 MB · 1개 선택")});
        Add(Mono, Token::Surface, 36, 16, {tr("E:\\Clouds\\QSync\\Music> _")});
        int Height = 0;
        for (const auto& Line : rows_) Height += Line.height_;
        setFixedHeight(Height);
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        const auto& Colors = fm::style::themeColorsFor(this);
        const int Left[] = {0, width() * 55 / 100, width() * 71 / 100, width()};
        int Y = 0;
        for (const auto& Line : rows_) {
            Painter.fillRect(0, Y, width(), Line.height_, Colors[Line.background_]);
            for (int I = 0; I < Line.text_.size(); ++I) {
                const int Right = Line.text_.size() == 1 ? width() : Left[I + 1];
                const QRect Cell(Left[I] + 9, Y, Right - Left[I] - 18, Line.height_);
                Painter.setFont(I && Line.background_ != Token::Head ? other_ : Line.font_);
                Painter.setPen(Colors[I ? Token::Fg2 : Token::Fg]);
                Painter.drawText(Cell, Qt::AlignVCenter | (I == 1 ? Qt::AlignRight : Qt::AlignLeft),
                    Painter.fontMetrics().elidedText(Line.text_[I], Qt::ElideRight, Cell.width()));
            }
            Y += Line.height_;
            Painter.setPen(Colors[Token::Grid]);
            Painter.drawLine(0, Y - 1, width(), Y - 1);
        }
        Painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }
private:
    struct Row {
        QFont font_;
        Token background_;
        int height_;
        QStringList text_;
    };
    QList<Row> rows_;
    QFont other_;
};

FontSettingsPage::FontSettingsPage(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("hc.settings.fonts");
    auto* Layout = new QVBoxLayout(this);
    auto* Top = new QHBoxLayout;
    auto* Header = new fm::ui::DialogHeader;
    Header->setTitle(tr("글꼴"));
    Header->setSubtitleWrap(true);
    Header->setSubtitle(tr("화면 글꼴 하나가 기준입니다. 제목 · 탭 · 상태 줄은 기준에 비례하고, 막대 높이는 글꼴에 맞춰 늘어납니다. 크기는 px(배율 100% 기준)로 통일합니다."));
    Top->addWidget(Header, 1);
    auto* Reset = new QPushButton(tr("이 페이지 기본값 복원(&R)"));
    Reset->setObjectName("hc.settings.restoreFonts");
    Top->addWidget(Reset, 0, Qt::AlignTop);
    Layout->addLayout(Top);
    auto* Scroll = new QScrollArea;
    Scroll->setObjectName("hc.settings.fontScroll");
    Scroll->setWidgetResizable(true);
    Scroll->setFrameShape(QFrame::NoFrame);
    Layout->addWidget(Scroll, 1);
    auto* Body = new QWidget;
    auto* Rows = new QVBoxLayout(Body);
    Rows->setContentsMargins(0, 0, 0, 0);
    Rows->setSpacing(12);
    auto* Base = card(Rows, tr("기본"));
    Base->addWidget(caption(tr("화면 글꼴"), tr("대화상자 본문 · 단추 · 창 · 탭 · 상태 줄 · 경로 줄 · 제목 · 도구 설명 · 진행 그래프")), 0, 0, 1, 2);
    Base->addWidget(caption(tr("고정폭 글꼴"), tr("명령줄 · 값 입력 · SID · 내장 텍스트 보기 · 이름 바꾸기 토큰 · 플러그인 텍스트 결과")), 1, 0, 1, 2);
    addChoice(Base, 0, "dialog", tr("화면 글꼴"), {tr("대화상자 글꼴"), "ui font", "dialog", tr("기본 글꼴")});
    addChoice(Base, 1, "mono", tr("고정폭 글꼴"), {"monospace", "mono", "coding"});

    auto* Table = new QWidget;
    searchable(Table, tr("역할별 크기"), {tr("제목 크기"), "scale", "ratio", tr("키 칩"), tr("배지")});
    Table->setProperty("hc.settings.choices", QStringList{});
    Base->addWidget(Table, 2, 0, 1, 4);
    auto* Roles = new QGridLayout(Table);
    Roles->setContentsMargins(0, 8, 0, 0);
    Roles->setHorizontalSpacing(14);
    Roles->setVerticalSpacing(5);
    Roles->setColumnStretch(0, 4);
    Roles->setColumnStretch(1, 3);
    int Column = 0;
    for (const auto& Name : {tr("역할별 크기 (화면 글꼴에 비례)"), tr("견본"), tr("15 px (기본)"), tr("지금 초안")})
        Roles->addWidget(note(Name, Label::FieldLabel), 0, Column++);
    const auto Add = [&](int Px, bool Bold, const QString& Title, const QString& Hint, const QString& Example) {
        const int Row = int(samples_.size()) + 1;
        auto* ExampleLabel = new QLabel(Example);
        ExampleLabel->setWordWrap(true);
        auto* Value = new QLabel;
        Value->setObjectName("hc.settings.role" + QString::number(Row));
        Roles->addWidget(caption(Title, Hint), Row, 0);
        Roles->addWidget(ExampleLabel, Row, 1);
        Roles->addWidget(new QLabel(pxText(Px, Bold)), Row, 2, Qt::AlignCenter);
        Roles->addWidget(Value, Row, 3, Qt::AlignCenter);
        samples_.append(Sample{Px, Bold, ExampleLabel, Value});
    };
    Add(15, false, tr("본문 · 단추 · 입력칸"), tr("대화상자 글자 · 확인 · 취소 단추 · 콤보 · 일반 입력칸"), tr("확인(O) · 취소(C)"));
    Add(15, true, tr("페이지 제목"), tr("이 페이지 맨 위의 ‘글꼴’"), tr("글꼴"));
    Add(12, false, tr("페이지 설명"), tr("제목 바로 아래 작은 글"), tr("화면 글꼴 하나가 기준입니다."));
    Add(13, true, tr("카드 제목"), tr("‘기본’ · ‘영역별’ 같은 묶음 제목"), tr("기본"));
    Add(13, false, tr("경로 줄"), tr("파일 패널 위 경로"), tr("E: › Clouds › QSync"));
    Add(12, false, tr("탭 · 상태 줄"), tr("패널 탭 · 패널 아래 상태"), tr("파일 3개 · 56.7 MB"));
    Add(11, false, tr("키 칩 · 배지"), tr("메뉴 단축키 칩 · 썸네일 배지"), tr("Ctrl+Q"));
    Base->addWidget(note(tr("글꼴 종류는 화면 글꼴입니다(키 칩 · 배지만 고정폭 종류). 크기는 화면 글꼴에 비례하며 기본값(15 px)에서 지금 크기와 같습니다.")), 3, 0, 1, 4);

    auto* Areas = card(Rows, tr("영역별"));
    Column = 0;
    for (const auto& Name : {tr("영역"), tr("방식"), tr("글꼴"), tr("크기")})
        Areas->addWidget(note(Name, Label::FieldLabel), 0, Column++);
    const auto Screen = tr("화면 글꼴 따름"), List = tr("목록 따름"), Custom = tr("직접 지정");
    addArea(Areas, "list", tr("파일 목록"), tr("이름 컬럼 · 행 높이 · 설정 미리보기(썸네일 · 열 구성 · 테마)"),
        {Custom, Screen}, {"custom", "screen"}, {tr("목록 글꼴"), "list"});
    // 기존 방식의 순서(색인)는 저장값과 시험이 기대하므로 직접 지정은 끝에 붙인다.
    addArea(Areas, "header", tr("컬럼 헤더 · 그룹 헤더"), tr("컬럼 이름 줄 · 묶음 제목 줄"),
        {List, Screen, Custom}, {"list", "screen", "custom"}, {"header", "group", tr("머리글"), tr("열 머리글"), tr("묶음")});
    addArea(Areas, "otherColumns", tr("다른 컬럼"), tr("이름 외 셀 · 크기 · 날짜 · 종류"),
        {tr("목록 −1 px"), List, Custom}, {"listMinus1", "list", "custom"}, {"column", tr("다른 열"), tr("크기 열"), tr("날짜 열")});
    addArea(Areas, "thumbnailCaption", tr("썸네일 캡션"), tr("타일 폭에 맞춰 줄바꿈"),
        {List, Screen, Custom}, {"list", "screen", "custom"}, {"thumbnail"});
    addArea(Areas, "systemGrid", tr("시스템 도구 표"), tr("프로세스 · 서비스 · 레지스트리 · 환경 변수"),
        {Screen, List, Custom}, {"screen", "list", "custom"}, {tr("프로세스"), tr("서비스"), tr("레지스트리"), tr("환경 변수"), "grid"});
    addArea(Areas, "menu", tr("메뉴"), tr("메뉴 막대 · 팝업 · HC 문맥 메뉴 · 위치 메뉴 · 외부 편집기 메뉴"),
        {tr("화면 글꼴 ± N px"), Custom}, {"screen", "custom"}, {tr("메뉴 글꼴"), "menu", tr("문맥 메뉴")});
    addArea(Areas, "code", tr("코드 · 경로 입력"), tr("스크립트 · Lua · 경로 입력칸 · 16진 열"),
        {tr("고정폭 따름"), Screen, Custom}, {"mono", "screen", "custom"}, {"mono", tr("스크립트"), "Lua", tr("경로 입력"), tr("16진")});
    addArea(Areas, "documentChrome", tr("문서 화면 틀"), tr("HC 안 빠른 보기 · F3 의 메뉴 · 도구 막대 · 상태 줄"),
        {Screen, tr("HyperViewer 기본"), Custom}, {"screen", "viewer", "custom"}, {"viewer", tr("빠른 보기"), "F3", tr("도구 막대"), tr("상태 줄")});
    const auto Fixed = tr("편집기 · 뷰어 · 비교");
    auto* Documents = caption(Fixed, tr("HyperEditor · HyperViewer · HyperCompare · 빠른 보기 · F3 의 문서 본문"));
    searchable(Documents, Fixed, {"editor", "viewer", "HyperEditor", "HyperCompare"});
    Areas->addWidget(Documents, 9, 0);
    Areas->addWidget(note(tr("각 프로그램 설정(고정)"), Label::Body), 9, 1);
    Areas->addWidget(note(tr("이 페이지에서 바꾸지 않음")), 9, 2, 1, 2);
    Areas->addWidget(note(tr("Windows 가 그리는 화면(파일 열기 · 저장 대화상자, 속성, 탐색기 문맥 메뉴, 창 제목 표시줄)과 플러그인 창은 이 설정을 따르지 않습니다. 화면 배율은 Windows 디스플레이 설정을 따릅니다.")), 10, 0, 1, 4);
    preview_ = new FontPreview;
    card(Rows, tr("미리보기"))->addWidget(preview_, 0, 0, 1, 4);
    Rows->addStretch();
    Scroll->setWidget(Body);
    connect(Reset, &QPushButton::clicked, this, [this] {
        Load(defaults::Appearance()["fonts"].toObject(), {});
        refresh(true);
    });
    Load(defaults::Appearance()["fonts"].toObject(), {});
}

void FontSettingsPage::addChoice(QGridLayout* Grid, int Row, const QString& Key, const QString& Title, const QStringList& Aliases)
{
    auto* Family = new QFontComboBox;
    Family->setObjectName("hc.settings." + Key + "Font");
    Family->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    Family->setMinimumContentsLength(10);
    if (Key == "mono") Family->setFontFilters(QFontComboBox::MonospacedFonts);
    if (!Aliases.isEmpty()) searchable(Family, Title, Aliases);
    else Family->setAccessibleName(tr("%1 글꼴").arg(Title));
    auto* Size = new QSpinBox;
    Size->setObjectName("hc.settings." + Key + (Key == "mono" ? "Size" : "FontSize"));
    Size->setAccessibleName(tr("%1 크기").arg(Title));
    Size->setProperty("hc.settings.skipIndex", true);
    // 범위 밖 값은 입력칸이 가까운 끝값으로 맞춘다. 영역 범위는 그 영역의 자동 방식이 낼 수 있는 크기다.
    Size->setRange(defaults::MinFontPx(Key), defaults::MaxFontPx(Key));
    Size->setSuffix(tr(" px"));
    Grid->addWidget(Family, Row, 2);
    Grid->addWidget(Size, Row, 3);
    choices_.insert(Key, {Family, Size});
    connect(Family, &QFontComboBox::currentFontChanged, this, [this] { refresh(true); });
    connect(Size, &QSpinBox::valueChanged, this, [this] { refresh(true); });
}

void FontSettingsPage::addArea(QGridLayout* Grid, const QString& Key, const QString& Title, const QString& Hint,
    const QStringList& Modes, const QStringList& Values, const QStringList& Aliases)
{
    const int Row = int(areas_.size()) + 1;
    Grid->addWidget(caption(Title, Hint), Row, 0);
    auto* Mode = new QComboBox;
    Mode->setObjectName("hc.settings." + Key + "Mode");
    searchable(Mode, Title, Aliases);
    for (int I = 0; I < Modes.size(); ++I) Mode->addItem(Modes[I], Values[I]);
    Grid->addWidget(Mode, Row, 1);
    auto* Family = new InheritedValue;
    auto* Size = new InheritedValue;
    Family->setObjectName("hc.settings." + Key + "Inherited");
    Size->setObjectName("hc.settings." + Key + "Pixels");
    Grid->addWidget(Family, Row, 2);
    Grid->addWidget(Size, Row, 3);
    areas_.append(Area{Key, Mode, Family, Size});
    addChoice(Grid, Row, Key, Title, {});
    if (Key == "menu") {
        offset_ = new QSpinBox;
        offset_->setObjectName("hc.settings.menuOffset");
        offset_->setAccessibleName(tr("화면 글꼴과 메뉴 크기 차이"));
        offset_->setRange(-4, 4);
        offset_->setSuffix(tr(" px"));
        Grid->addWidget(offset_, Row, 3);
        connect(offset_, &QSpinBox::valueChanged, this, [this] { refresh(true); });
    }
    connect(Mode, &QComboBox::currentIndexChanged, this, [this, Key, Mode] {
        // 처음 직접 지정으로 바꾸면 지금 보이던 자동 값에서 시작해 화면이 튀지 않게 한다.
        const bool Custom = Mode->currentData().toString() == "custom";
        if (!loading_ && Custom && !seeded_.contains(Key) && inherited_.contains(Key)) {
            const auto Input = choices_.value(Key);
            const auto& [Face, Px] = inherited_[Key];
            loading_ = true;
            Input.family_->setCurrentFont(Face);
            Input.size_->setValue(qRound(Px));
            loading_ = false;
        }
        if (Custom) seeded_.insert(Key);
        refresh(true);
    });
}

void FontSettingsPage::Load(const QJsonObject& Fonts, const QJsonObject& General)
{
    loading_ = true;
    for (auto It = choices_.cbegin(); It != choices_.cend(); ++It) {
        const bool Mono = It.key() == "mono";
        const bool Role = It.key() == "dialog" || It.key() == "list" || It.key() == "menu";
        const auto Face = Mono ? QFont(General["monoFontFamily"].toString(defaults::DefaultValue("general/monoFontFamily").toString()))
                        : Role ? theme::DisplayFont(Fonts, It.key()) : theme::AreaFont(Fonts, It.key());
        It->family_->setCurrentFont(Face);
        It->size_->setValue(Mono ? General["monoFontPx"].toInt(defaults::DefaultValue("general/monoFontPx").toInt()) : theme::DisplayFontPx(Face));
    }
    for (const auto& Row : areas_) {
        // 목록 · 메뉴만 방식을 자기 레코드에 두고, 나머지 영역은 areas 에 둔다.
        const bool Own = Row.key_ == "list" || Row.key_ == "menu";
        const QJsonValue Mode = Own ? Fonts[Row.key_].toObject()["mode"] : Fonts["areas"].toObject()[Row.key_];
        Row.mode_->setCurrentIndex(qMax(0, Row.mode_->findData(Mode.toString())));
    }
    offset_->setValue(Fonts["menu"].toObject()["offset"].toInt());
    // 저장된 직접 지정 글꼴이 있는 영역은 그 값을 그대로 다시 쓴다.
    seeded_ = {"list", "menu"};
    for (const auto& Row : areas_)
        if (Fonts.contains(Row.key_)) seeded_.insert(Row.key_);
    loading_ = false;
    refresh(false);
}

QJsonObject FontSettingsPage::Fonts(QJsonObject Current) const
{
    const auto Mode = [this](const QString& Key) {
        for (const auto& Row : areas_)
            if (Row.key_ == Key) return Row.mode_->currentData().toString();
        return QString();
    };
    for (auto It = choices_.cbegin(); It != choices_.cend(); ++It) {
        if (It.key() == "mono") continue;
        // 영역 레코드는 직접 지정일 때만 쓴다. 다른 방식으로 바꿔도 이전 레코드는 남겨 다시 고를 때 쓴다.
        const bool Role = It.key() == "dialog" || It.key() == "list" || It.key() == "menu";
        if (!Role && Mode(It.key()) != "custom") continue;
        auto Font = Current[It.key()].toObject();
        Font["family"] = It->family_->currentFont().family();
        defaults::SetFontSize(Font, It->size_->value());
        if (It.key() == "menu") Font["offset"] = offset_->value();
        Current[It.key()] = Font;
    }
    auto Areas = Current["areas"].toObject();
    for (const auto& Row : areas_) {
        const auto Value = Row.mode_->currentData().toString();
        if (Row.key_ == "list" || Row.key_ == "menu") {
            auto Font = Current[Row.key_].toObject();
            Font["mode"] = Value;
            Current[Row.key_] = Font;
        } else Areas[Row.key_] = Value;
    }
    Current["areas"] = Areas;
    return defaults::EffectiveFonts(Current);
}

void FontSettingsPage::StoreGeneral(QJsonObject& General) const
{
    const auto Mono = choices_.value("mono");
    General["monoFontFamily"] = Mono.family_->currentFont().family();
    General["monoFontPx"] = Mono.size_->value();
}

void FontSettingsPage::refresh(bool Edited)
{
    if (loading_ || !preview_) return;
    const theme::AreaFonts Draft(Fonts({}));
    const auto Fixed = choices_.value("mono");
    const auto Mono = fm::style::pixelFontExact(Fixed.family_->currentFont(), Fixed.size_->value());
    for (const auto& Choice : std::as_const(choices_))
        Choice.size_->setToolTip(tr("%1–%2 px · ≈ %3 pt").arg(Choice.size_->minimum()).arg(Choice.size_->maximum())
            .arg(defaults::FontPointSize(Choice.size_->value())));
    for (const auto& Example : std::as_const(samples_)) {
        const qreal Px = Example.px_ * theme::DisplayFontPx(Draft.screen_) / 15.0;
        Example.text_->setFont(fm::style::pixelFontExact(Example.px_ == 11 ? Mono : Draft.screen_, Px,
            Example.bold_ ? QFont::DemiBold : QFont::Normal));
        Example.size_->setText(pxText(qRound(Px), Example.bold_));
    }
    for (const auto& Row : std::as_const(areas_)) {
        const auto Key = Row.key_;
        const bool Custom = Row.mode_->currentData().toString() == "custom";
        const auto Input = choices_.value(Key);
        Input.family_->setVisible(Custom);
        Input.size_->setVisible(Custom);
        Row.family_->setVisible(!Custom);
        Row.size_->setVisible(!Custom && Key != "menu");
        if (Key == "menu") offset_->setVisible(!Custom);
        QFont Face = Draft.screen_;
        if (Key == "list" || Key == "otherColumns") Face = Draft.list_;
        if (Key == "header") Face = Draft.header_;
        if (Key == "thumbnailCaption") Face = Draft.caption_;
        if (Key == "systemGrid") Face = Draft.grid_;
        if (Key == "menu") Face = Draft.menu_;
        if (Key == "code") Face = Draft.code_.value_or(Draft.screenCode_ ? Draft.screen_ : Mono);
        if (Key == "documentChrome") Face = Draft.chrome_;
        const bool Viewer = Key == "documentChrome" && Draft.viewer_;
        qreal Px = Key == "otherColumns" ? Draft.otherPx_ : Key == "thumbnailCaption" ? Draft.captionPx_ : theme::DisplayFontPx(Face);
        QString Size = pxText(qRound(Px));
        if (Key == "thumbnailCaption") Size = tr("%1 px").arg(Px, 0, 'f', qFuzzyCompare(Px, qRound(Px)) ? 0 : 1);
        if (!Custom && !Viewer) inherited_.insert(Key, {Face, Px});
        if (Key == "menu") offset_->setToolTip(tr("메뉴 크기 %1").arg(Size));
        Row.family_->setText(Viewer ? tr("HyperViewer 기본") : Face.family());
        Row.family_->setToolTip(Row.family_->text());
        Row.size_->setText(Viewer ? tr("기본") : Size);
    }
    preview_->SetDraft(Draft, Mono);
    if (onChanged_) onChanged_(Draft.list_, Draft.caption_, Draft.captionBase_, Edited);
}
}
