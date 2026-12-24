#include "stdafx.h"
#include "comicSettingsPage.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicMatch.hpp"
#include "comicTable.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QComboBox>
#include <QFileInfo>
#include <QHeaderView>
#include <QLineEdit>
#include <QScreen>
#include <QScrollArea>
#include <QTableWidget>
#include <QVBoxLayout>
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/CardForm.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Switch.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicSettingsPage, "hc.comic.settingsPage")

namespace hc::comic
{
    using fm::ui::Button;
    using fm::ui::Label;
    namespace
    {
        constexpr int InputWidth = 208, RowGap = 8, Edge = 16;
        // One card: the name on the left, its control at the right edge, a hint below both.
        class Rows
        {
        public:
            Rows(fm::ui::CardColumns* Columns, int Column, const QString& Title)
            {
                card_ = new fm::ui::Card(Title); Columns->addCard(Column, card_);
                rows_ = new QVBoxLayout(card_); rows_->setContentsMargins(Edge, Edge, Edge, Edge); rows_->setSpacing(RowGap);
            }
            void Add(const QString& Name, QWidget* Control)
            {
                auto* Line = new QHBoxLayout; Line->setSpacing(Edge); auto* Text = new Label(Name, Label::Body); Text->setBuddy(Control); Text->setWordWrap(true); Text->setMinimumHeight(32);
                Control->setAccessibleName(Name); if (qobject_cast<QComboBox*>(Control)) { Control->setMinimumWidth(120); Control->setMaximumWidth(InputWidth); }
                Line->addWidget(Text, 1); Line->addWidget(Control, qobject_cast<QComboBox*>(Control) ? 1 : 0, Qt::AlignVCenter); rows_->addLayout(Line);
            }
            void Hint(const QString& Text) { auto* Help = new Label(Text, Label::Help); Help->setWordWrap(true); rows_->addWidget(Help); }
            void Add(QLayout* Line) { rows_->addLayout(Line); }
        private:
            fm::ui::Card* card_;
            QVBoxLayout* rows_;
        };
        // A value of the file which the list does not offer is shown, not replaced.
        void Choose(QComboBox* Combo, int Value, const QString& Other = {})
        {
            int At = Combo->findData(Value);
            if (At < 0 && !Other.isEmpty()) { Combo->addItem(Other, Value); At = Combo->count() - 1; }
            Combo->setCurrentIndex(qMax(0, At));
        }
        template <class Enum> Enum Chosen(const QComboBox* Combo) { return static_cast<Enum>(Combo->currentData().toInt()); }
        QStringList Words(const QString& Text)
        {
            QStringList Out;
            for (const auto& Word : Text.split(',', Qt::SkipEmptyParts)) if (const auto One = Word.simplified(); !One.isEmpty() && !Out.contains(One, Qt::CaseInsensitive)) Out << One;
            return Out;
        }
        struct Example { const char* name_; const char* folder_; const char* does_; };
        constexpr Example Examples[]{
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "[한여울] 별빛 서점의 고양이 1-12 (완)"), "/", QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "맨 앞 대괄호는 작가, (완)과 [완결]은 완결 표시로 봅니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "별빛 서점의 고양이 01권 (2024) (Digital).cbz"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "[한여울] 별빛 서점의 고양이"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "작가는 위 폴더에서 가져오고 연도와 Digital은 버립니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "강철의 정원사 - 서이안 v03 [예시출판].cbz"), "", QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "뒤쪽 대괄호는 출판사로 봅니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "오후 네 시의 탐정 상.cbz"), "", QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "상·중·하는 1·2·3, 전권·후권은 1·2로 셉니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "별빛 서점의 고양이 3권 15화.cbz"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "[한여울] 별빛 서점의 고양이"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "권은 Volume, 화는 Number에 넣습니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "북쪽 등대지기 시즌2 15화.cbz"), "", QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "시즌은 제목에 남기고 Volume에도 넣습니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "별빛 서점의 고양이 외전 02.cbz"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "[한여울] 별빛 서점의 고양이 1-12"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "외전은 다른 작품으로 찾습니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "별빛 서점의 고양이 SP01.cbz"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "[한여울] 별빛 서점의 고양이"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "Format에 Special을 넣습니다.")},
            {QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "별빛 서점의 고양이 12.5화 [1200px][스캔].cbz"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "[한여울] 별빛 서점의 고양이"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "크기와 작업 표시는 버립니다.")},
            {"IMG_0291.zip", QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "별빛 서점의 고양이"), QT_TRANSLATE_NOOP("hc::comic::ComicRulesDialog", "자동으로 매칭하지 않고 확인을 요청합니다. “다운로드”, “새 폴더”는 제목으로 쓰지 않습니다.")}};

        // A folder has no extension: "/" marks one, and so does a name without a known one.
        BookName Read(const QString& Name, const QString& Folder, const NameRules& Rules)
        {
            static const QStringList Types{"cbz", "cbr", "cb7", "zip", "zipx", "7z", "rar"};
            const QFileInfo File(Name); const bool Book = Types.contains(File.suffix().toLower());
            return ParseComicName(Book ? File.completeBaseName() : Name, Folder.size() > 1 ? QStringList{Folder} : QStringList{}, {}, !Book, Rules);
        }
        QString NumberText(const BookName& Name)
        {
            using Unit = BookName::Unit; QStringList Out;
            const auto Mark = Name.unit_ == Unit::Chapter ? QObject::tr("화") : QObject::tr("권");
            if (Name.special_) Out << QObject::tr("특별편 %1").arg(*Name.special_);
            if (Name.season_) Out << QObject::tr("시즌 %1").arg(*Name.season_);
            if (Name.last_) Out << QStringLiteral("%1–%2%3").arg(Name.first_.value_or(1)).arg(*Name.last_).arg(Mark);
            else
            {
                if (Name.volume_ && !Name.season_) Out << QObject::tr("%1권").arg(*Name.volume_) + (Name.volumeTitle_.isEmpty() ? QString{} : '(' + Name.volumeTitle_ + ')');
                if (!Name.number_.isEmpty() && Name.unit_ == Unit::Chapter) Out << Name.number_ + (Name.part_ ? QStringLiteral("-%1").arg(*Name.part_) : QString{}) + Mark;
            }
            if (Name.complete_) Out << QObject::tr("완결");
            return Out.isEmpty() ? QObject::tr("없음") : Out.join(QStringLiteral(" · "));
        }
        QTableWidgetItem* Cell(const QString& Text) { auto* Item = new QTableWidgetItem(Text); Item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable); Item->setToolTip(Text); return Item; }
        QTableWidget* Table(const char* Name, const QString& Spoken, const QStringList& Heads)
        {
            auto* Out = new QTableWidget; Out->setObjectName(Name); Out->setAccessibleName(Spoken); Out->setColumnCount(int(Heads.size())); Out->setHorizontalHeaderLabels(Heads);
            Out->verticalHeader()->hide(); Out->setShowGrid(false); Out->setWordWrap(true); Out->setSelectionBehavior(QAbstractItemView::SelectRows); Out->setSelectionMode(QAbstractItemView::SingleSelection);
            Out->setEditTriggers(QAbstractItemView::NoEditTriggers); Out->setTabKeyNavigation(false); Out->setItemDelegate(new CellDelegate(Out)); Out->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); Out->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter); Out->horizontalHeader()->setHighlightSections(false);
            return Out;
        }
    }

    QString DirectNotice()
    {
        return QObject::tr("프로그램이 리디북스를 대신 여는 방법은 리디 이용약관에 어긋날 수 있고, 계정이 제한될 수 있습니다.\n\n‘찾기’를 누를 때 검색 결과 페이지를 로그인하지 않은 상태로 한 번만 엽니다. 막히면 다시 시도하지 않고 브라우저에서 고르기로 바꿉니다.");
    }

    ComicSettingsPage::ComicSettingsPage(QWidget* Parent) : QWidget(Parent)
    {
        setObjectName("hc.settings.comic");
        using S = ComicSettings; const auto At = [](auto Value) { return static_cast<int>(Value); };
        auto* Root = new QVBoxLayout(this); auto* Columns = new fm::ui::CardColumns(2); Columns->setObjectName("hc.settings.comic.columns"); Root->addWidget(Columns); Root->addStretch(1);

        Rows Menu(Columns, 0, tr("메뉴와 여는 위치"));
        menu_ = toggle("menu", tr("만화 파일의 문맥 메뉴에 표시")); Menu.Add(menu_->accessibleName(), menu_);
        single_ = choice("single", {tr("팝업"), tr("패널 아래"), tr("반대 패널")}, {At(OpenPlace::Popup), At(OpenPlace::Below), At(OpenPlace::Opposite)}); Menu.Add(tr("파일 1개를 골랐을 때"), single_);
        several_ = choice("several", {tr("반대 패널"), tr("패널 아래")}, {At(OpenPlace::Opposite), At(OpenPlace::Below)}); Menu.Add(tr("파일을 여러 개 골랐을 때"), several_);
        afterEnter_ = choice("afterEnter", {tr("닫기"), tr("그대로 두기")}, {1, 0}); Menu.Add(tr("Enter로 저장한 뒤"), afterEnter_);

        Rows Find(Columns, 0, tr("찾기"));
        finder_ = choice("finder", {tr("공식 API"), tr("리디북스")}, {At(S::Finder::Services), At(S::Finder::Ridi)}); Find.Add(tr("먼저 찾을 곳"), finder_);
        ridi_ = choice("ridi", {tr("브라우저에서 고르기"), tr("바로 찾기"), tr("사용 안 함")}, {At(S::RidiMode::Pick), At(S::RidiMode::Direct), -1}); Find.Add(tr("리디북스에서 찾는 방법"), ridi_);
        Find.Hint(tr("“바로 찾기”로 바꾸면 약관과 계정 정지 위험을 한 번 안내합니다."));
        certain_ = choice("certain", {}, {}); for (const int Value : {95, 90, 85, 80}) certain_->addItem(tr("%1% 이상").arg(Value), Value); Find.Add(tr("“확실”로 표시할 일치율"), certain_);
        cover_ = toggle("cover", tr("찾은 표지를 파일에 넣기")); Find.Add(cover_->accessibleName(), cover_);
        Find.Hint(tr("켜면 저장할 때 맨 앞에 새 쪽으로 넣습니다. 한 권만 넣으려면 편집 화면의 “표지 넣기”를 쓰세요."));
        auto* Links = new QHBoxLayout; Links->setSpacing(Edge); auto* Open = new Button(tr("이름 분석 규칙…")); Open->setObjectName("hc.comic.rules"); auto* Services = new Button(tr("온라인 서비스에서 키와 약관 보기")); Services->setObjectName("hc.comic.services"); Services->setRole(Button::Link);
        Links->addWidget(Open); Links->addWidget(Services); Links->addStretch(1); Find.Add(Links);

        Rows Values(Columns, 1, tr("ComicInfo 값"));
        volume_ = choice("volume", {QStringLiteral("Volume (Kavita)"), QStringLiteral("Number (Komga)")}, {At(S::VolumeElement::Volume), At(S::VolumeElement::Number)}); Values.Add(tr("권 번호를 넣는 요소"), volume_);
        Values.Hint(tr("Komga를 쓰면 Number를 고르세요. 둘 다 넣지 않는 것이 좋습니다."));
        count_ = choice("count", {tr("완결된 작품만"), tr("늘 넣기"), tr("넣지 않기")}, {At(S::CountPolicy::Completed), At(S::CountPolicy::Always), At(S::CountPolicy::Never)}); Values.Add(tr("총 권수(Count)"), count_);
        direction_ = choice("direction", {tr("스마트"), tr("왼쪽→오른쪽"), tr("오른쪽→왼쪽"), tr("넣지 않기")}, {At(S::Direction::Smart), At(S::Direction::LeftToRight), At(S::Direction::RightToLeft), At(S::Direction::None)}); Values.Add(tr("읽는 방향"), direction_);
        Values.Hint(tr("웹툰은 넣지 않고, 국내 만화는 왼쪽→오른쪽, 그 밖은 오른쪽→왼쪽으로 넣습니다."));
        summary_ = toggle("summary", tr("책 소개 넣기")); Values.Add(summary_->accessibleName(), summary_);
        pages_ = toggle("pages", tr("쪽 정보 넣기")); Values.Add(pages_->accessibleName(), pages_);
        rating_ = toggle("rating", tr("별점 넣기")); Values.Add(rating_->accessibleName(), rating_);

        Rows Save(Columns, 1, tr("저장"));
        existing_ = choice("existing", {tr("빈 항목만 채우기"), tr("새 값으로 바꾸기"), tr("건너뛰기")}, {At(S::Existing::FillEmpty), At(S::Existing::Overwrite), At(S::Existing::Skip)}); Save.Add(tr("이미 정보가 있으면"), existing_);
        rar_ = choice("rar", {tr("저장할 때 묻기"), tr("CBZ로 바꾸고 원본 유지"), tr("XML만 따로 저장")}, {At(S::RarPolicy::Ask), At(S::RarPolicy::Convert), At(S::RarPolicy::Sidecar)}); Save.Add(QStringLiteral("CBR · RAR"), rar_);
        keepTime_ = toggle("keepTime", tr("파일 수정 시각 유지")); Save.Add(keepTime_->accessibleName(), keepTime_);
        keepDays_ = choice("keepDays", {tr("7일"), tr("30일"), tr("90일"), tr("지우지 않음")}, {7, 30, 90, 0}); Save.Add(tr("이전 ComicInfo.xml 보관"), keepDays_);

        menu_->setProperty("hc.settings.aliases", QStringList{"ComicInfo", "comic", "manga", tr("웹툰"), "CBZ"}); ridi_->setProperty("hc.settings.aliases", QStringList{"RIDI", "ridibooks", tr("리디")});
        finder_->setProperty("hc.settings.aliases", QStringList{"KMAS", "YES24", tr("만화규장각")}); volume_->setProperty("hc.settings.aliases", QStringList{"Kavita", "Komga"});

        connect(ridi_, &QComboBox::activated, this, &ComicSettingsPage::askDirect);
        const auto Ridi = [this] { const bool On = ridi_->currentData().toInt() >= 0; if (!On) Choose(finder_, int(ComicSettings::Finder::Services)); finder_->setEnabled(On); };
        connect(ridi_, &QComboBox::currentIndexChanged, this, Ridi);
        connect(Services, &Button::clicked, this, &ComicSettingsPage::servicesRequested);
        connect(Open, &Button::clicked, this, [this] { ComicRulesDialog Dialog(rules_, this); if (Dialog.exec() != QDialog::Accepted || Dialog.Rules() == rules_) return; rules_ = Dialog.Rules(); emit edited(); });
        Load({});
    }
    QComboBox* ComicSettingsPage::choice(const char* Name, const QStringList& Texts, const QList<int>& Values)
    {
        auto* Out = new QComboBox; Out->setObjectName(QStringLiteral("hc.comic.") + QLatin1StringView(Name)); Out->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon); Out->setMinimumContentsLength(10);
        for (qsizetype I = 0; I < Texts.size(); ++I) Out->addItem(Texts[I], Values[I]);
        connect(Out, &QComboBox::currentIndexChanged, this, &ComicSettingsPage::edited); return Out;
    }
    fm::ui::Switch* ComicSettingsPage::toggle(const char* Name, const QString& Text)
    {
        auto* Out = new fm::ui::Switch; Out->setObjectName(QStringLiteral("hc.comic.") + QLatin1StringView(Name)); Out->setAccessibleName(Text);
        connect(Out, &QCheckBox::toggled, this, &ComicSettingsPage::edited); return Out;
    }
    void ComicSettingsPage::askDirect(int Index)
    {
        if (notice_ || ridi_->itemData(Index).toInt() != int(ComicSettings::RidiMode::Direct)) return;
        hc::ui::MessageDialog Ask(QMessageBox::Question, tr("리디북스에서 바로 찾기"), DirectNotice(), QMessageBox::Cancel, this);
        auto* Go = Ask.addButton(tr("바로 찾기"), QMessageBox::AcceptRole); Ask.setDefaultButton(QMessageBox::Cancel); Ask.exec();
        if (Ask.clickedButton() == Go) notice_ = true; else Choose(ridi_, int(ComicSettings::RidiMode::Pick));
    }
    void ComicSettingsPage::Load(const ComicSettings& Settings)
    {
        const QSignalBlocker Guard(this); const auto Pick = [](QComboBox* Combo, auto Value) { Choose(Combo, static_cast<int>(Value)); };
        menu_->setChecked(Settings.menu_); Pick(single_, Settings.single_); Pick(several_, Settings.several_); Pick(afterEnter_, Settings.closeOnEnter_);
        Pick(ridi_, Settings.ridi_ ? int(Settings.ridiMode_) : -1); Pick(finder_, Settings.ridi_ ? Settings.finder_ : ComicSettings::Finder::Services);
        Choose(certain_, Settings.certain_, tr("%1% 이상").arg(Settings.certain_)); cover_->setChecked(Settings.cover_);
        Pick(volume_, Settings.volume_); Pick(count_, Settings.count_); Pick(direction_, Settings.direction_); summary_->setChecked(Settings.summary_); pages_->setChecked(Settings.pages_); rating_->setChecked(Settings.rating_);
        Pick(existing_, Settings.existing_); Pick(rar_, Settings.rar_); keepTime_->setChecked(Settings.keepTime_); Choose(keepDays_, Settings.keepDays_, tr("%1일").arg(Settings.keepDays_));
        rules_ = Settings.names_; notice_ = Settings.ridiNotice_;
    }
    ComicSettings ComicSettingsPage::Store(ComicSettings Base) const
    {
        Base.menu_ = menu_->isChecked(); Base.single_ = Chosen<OpenPlace>(single_); Base.several_ = Chosen<OpenPlace>(several_); Base.closeOnEnter_ = afterEnter_->currentData().toBool();
        // Switched off, the way to look there stays for the next time.
        Base.ridi_ = ridi_->currentData().toInt() >= 0; if (Base.ridi_) Base.ridiMode_ = Chosen<ComicSettings::RidiMode>(ridi_);
        Base.finder_ = Chosen<ComicSettings::Finder>(finder_); Base.certain_ = certain_->currentData().toInt(); Base.cover_ = cover_->isChecked();
        Base.volume_ = Chosen<ComicSettings::VolumeElement>(volume_); Base.count_ = Chosen<ComicSettings::CountPolicy>(count_); Base.direction_ = Chosen<ComicSettings::Direction>(direction_);
        Base.summary_ = summary_->isChecked(); Base.pages_ = pages_->isChecked(); Base.rating_ = rating_->isChecked();
        Base.existing_ = Chosen<ComicSettings::Existing>(existing_); Base.rar_ = Chosen<ComicSettings::RarPolicy>(rar_); Base.keepTime_ = keepTime_->isChecked(); Base.keepDays_ = keepDays_->currentData().toInt();
        Base.names_ = rules_; Base.ridiNotice_ |= notice_; return Base;
    }

    ComicRulesDialog::ComicRulesDialog(const NameRules& Rules, QWidget* Parent) : QDialog(Parent)
    {
        setObjectName("comicRulesDialog"); setWindowTitle(tr("이름 분석 규칙")); setWindowFlags(windowFlags() | Qt::WindowMaximizeButtonHint); setMinimumSize(720, 480);
        const auto Room = (Parent ? Parent->screen() : screen())->availableGeometry().size(); resize(QSize(1120, 800).boundedTo(Room - QSize(48, 80)));
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);
        auto* Scroll = new QScrollArea; Scroll->setWidgetResizable(true); Scroll->setFrameShape(QFrame::NoFrame); auto* Inside = new QWidget; Scroll->setWidget(Inside); Root->addWidget(Scroll, 1);
        auto* Body = new QVBoxLayout(Inside); Body->setContentsMargins(Edge, Edge, Edge, Edge); Body->setSpacing(Edge);
        auto* About = new Label(tr("파일 이름에서 작가, 제목, 권·화를 읽습니다. 파일 이름에 없는 값은 폴더 이름에서 찾습니다."), Label::Description); About->setWordWrap(true); Body->addWidget(About);

        const auto Field = [&](const QString& Name, const char* Id, const QString& Hint, const QString& Help) {
            auto* Box = new QVBoxLayout; Box->setSpacing(4); auto* Caption = new Label(Name, Label::FieldLabel); auto* Input = new QLineEdit; Input->setObjectName(Id); Input->setPlaceholderText(Hint); Input->setAccessibleName(Name); Input->setClearButtonEnabled(true);
            Caption->setBuddy(Input); Box->addWidget(Caption); Box->addWidget(Input); if (!Help.isEmpty()) { auto* Text = new Label(Help, Label::Help); Text->setWordWrap(true); Box->addWidget(Text); } return std::pair(Box, Input); };
        auto [TryBox, TryInput] = Field(tr("이름으로 시험하기"), "comicRulesName", tr("파일이나 폴더 이름"), {}); name_ = TryInput; Body->addLayout(TryBox);
        parts_ = new NameParts; TryBox->addWidget(parts_); reading_ = new Label({}, Label::Body); reading_->setObjectName("comicRulesReading"); reading_->setWordWrap(true); TryBox->addWidget(reading_);
        auto* Mine = new QHBoxLayout; Mine->setSpacing(Edge); Body->addLayout(Mine);
        auto [DropBox, DropInput] = Field(tr("이름에서 버릴 낱말"), "comicRulesDrop", tr("쉼표로 나누기"), tr("작업 그룹 이름처럼 제목이 아닌 낱말을 적습니다. 대괄호 안에 있어도 버립니다.")); drop_ = DropInput; drop_->setText(Rules.drop_.join(QStringLiteral(", "))); DropBox->addStretch(1); Mine->addLayout(DropBox, 1);
        auto [FolderBox, FolderInput] = Field(tr("제목으로 쓰지 않을 폴더"), "comicRulesFolders", tr("쉼표로 나누기"), tr("“다운로드”, “새 폴더”, “만화”는 적지 않아도 쓰지 않습니다.")); folders_ = FolderInput; folders_->setText(Rules.folders_.join(QStringLiteral(", "))); FolderBox->addStretch(1); Mine->addLayout(FolderBox, 1);

        Body->addWidget(new Label(tr("읽는 방법"), Label::Heading));
        table_ = Table("comicRulesTable", tr("읽는 방법"), {tr("이름"), tr("작가"), tr("제목"), tr("권 · 화"), tr("처리")}); table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed); table_->setRowCount(int(std::size(Examples))); Body->addWidget(table_);
        Body->addWidget(new Label(tr("일치율"), Label::Heading));
        auto* Score = score_ = Table("comicRulesScore", tr("일치율"), {tr("비교"), tr("점수"), tr("기준")}); Score->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed); Score->setColumnWidth(0, 144); Score->setColumnWidth(1, 104); Score->setRowCount(3); Body->addWidget(Score);
        const QStringList Texts[]{{tr("제목"), tr("최대 60"), tr("띄어쓰기, 문장 부호, 완결 표시를 뺀 뒤 비교합니다. 한쪽에만 “개정판” 같은 표시가 있으면 3점을 뺍니다.")},
            {tr("작가"), tr("최대 25"), tr("이름에 작가가 없으면 이 점수를 빼고 100점으로 환산합니다.")}, {tr("권수 · 단위"), tr("최대 15"), tr("권수가 같으면 15점, 일부만 있으면 10점입니다. 권과 화가 다르거나 파일의 마지막 권이 총 권수보다 크면 0점입니다.")}};
        for (int Row = 0; Row < 3; ++Row) for (int Column = 0; Column < 3; ++Column) Score->setItem(Row, Column, Cell(Texts[Row][Column]));
        auto* Certain = new Label(tr("설정한 일치율 이상이고 다음 후보와 5% 이상 차이 날 때만 “확실”로 표시합니다."), Label::Help); Certain->setWordWrap(true); Body->addWidget(Certain); Body->addStretch(1);
        // Both tables show every row: the window scrolls, not the tables.
        for (auto* One : {table_, Score}) { One->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); One->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); One->installEventFilter(this); }

        auto* Band = new QWidget; Band->setObjectName("comicRulesFoot"); auto* Foot = new QHBoxLayout(Band); Foot->setContentsMargins(Edge, 12, Edge, 12); Foot->setSpacing(8);
        auto* Clear = new Button(tr("내 규칙 지우기")); Clear->setObjectName("comicRulesClear"); auto* Cancel = new Button(tr("취소")); auto* Done = new Button(tr("확인")); Done->setObjectName("comicRulesOk"); Done->setRole(Button::Primary); Done->setDefault(true);
        for (auto* One : {Clear, Cancel}) One->setAutoDefault(false); Foot->addWidget(Clear); Foot->addStretch(1); Foot->addWidget(Cancel); Foot->addWidget(Done); Root->addWidget(Band);
        connect(Clear, &Button::clicked, this, [this] { drop_->clear(); folders_->clear(); }); connect(Cancel, &Button::clicked, this, &QDialog::reject); connect(Done, &Button::clicked, this, &QDialog::accept);
        for (auto* Input : {name_, drop_, folders_}) connect(Input, &QLineEdit::textChanged, this, &ComicRulesDialog::refresh);
        name_->setMaxLength(512); drop_->setMaxLength(2000); folders_->setMaxLength(2000); refresh();
    }
    NameRules ComicRulesDialog::Rules() const { return NameRules{Words(drop_->text()), Words(folders_->text())}; }
    void ComicRulesDialog::Try(const QString& Name) { name_->setText(Name); name_->selectAll(); name_->setFocus(); }
    QString ComicRulesDialog::Reading() const { return reading_->text(); }
    bool ComicRulesDialog::eventFilter(QObject* Of, QEvent* Event)
    {
        if ((Of == table_ || Of == score_) && (Event->type() == QEvent::Resize || Event->type() == QEvent::Show || Event->type() == QEvent::StyleChange || Event->type() == QEvent::FontChange)) fit(static_cast<QTableWidget*>(Of));
        return QDialog::eventFilter(Of, Event);
    }
    void ComicRulesDialog::fit(QTableWidget* One)
    {
        // The width decides how the texts wrap, and that the height.
        const int Room = One->width() - 2 * One->frameWidth(); int Last = Room; const auto Give = [&](int Column, int Width) { One->setColumnWidth(Column, Width); Last -= Width; };
        if (One == table_) { Give(0, Room * 32 / 100); Give(1, qMax(80, Room * 8 / 100)); Give(2, Room * 17 / 100); Give(3, qMax(112, Room * 12 / 100)); }
        else { Give(0, qMin(144, Room * 2 / 10)); Give(1, 88); }
        One->setColumnWidth(One->columnCount() - 1, Last); int High = One->horizontalHeader()->sizeHint().height() + 2 * One->frameWidth();
        for (int Row = 0; Row < One->rowCount(); ++Row) { One->setRowHeight(Row, qMax(32, static_cast<QAbstractItemView*>(One)->sizeHintForRow(Row) + 8)); High += One->rowHeight(Row); }
        One->setFixedHeight(High);
    }
    void ComicRulesDialog::refresh()
    {
        const auto Now = Rules(); const auto Text = name_->text().trimmed(); const auto None = tr("없음");
        parts_->setVisible(!Text.isEmpty()); reading_->setVisible(!Text.isEmpty());
        if (!Text.isEmpty())
        {
            // A path is read with the folders above it.
            auto Parts = QString(Text).replace('\\', '/').split('/', Qt::SkipEmptyParts); const auto Name = Parts.isEmpty() ? QString{} : Parts.takeLast(); const auto Out = Read(Name, Parts.isEmpty() ? QString{} : Parts.last(), Now);
            QList<NameParts::Part> Show; if (!Out.authors_.isEmpty()) Show << NameParts::Part{Out.authors_.join(QStringLiteral(", ")), tr("작가")}; if (!Out.title_.isEmpty()) Show << NameParts::Part{Out.title_, tr("제목")};
            if (const auto Number = NumberText(Out); Number != QObject::tr("없음")) Show << NameParts::Part{Number, tr("권 · 화")}; if (!Out.publisher_.isEmpty()) Show << NameParts::Part{Out.publisher_, tr("출판사")};
            parts_->SetParts(Show); parts_->setVisible(!Show.isEmpty());
            reading_->setText(Out.Searchable() ? tr("찾을 말: %1").arg(Out.Query()) : tr("제목을 찾지 못했습니다. 폴더 이름을 함께 적어 보세요. 예: 별빛 서점의 고양이/01.cbz"));
        }
        for (int Row = 0; Row < int(std::size(Examples)); ++Row)
        {
            const auto& One = Examples[Row]; const auto Name = tr(One.name_); const auto Folder = *One.folder_ && QByteArrayView(One.folder_) != "/" ? tr(One.folder_) : QString{}; const auto Out = Read(Name, Folder, Now);
            const QString Values[]{Name, Out.authors_.isEmpty() ? None : Out.authorsFromFolder_ ? tr("%1 (폴더)").arg(Out.authors_.join(QStringLiteral(", "))) : Out.authors_.join(QStringLiteral(", ")),
                Out.title_.isEmpty() ? None : Out.titleFromFolder_ ? tr("%1 (폴더)").arg(Out.title_) : Out.title_, NumberText(Out), tr(One.does_)};
            for (int Column = 0; Column < 5; ++Column) if (auto* Item = table_->item(Row, Column)) { Item->setText(Values[Column]); Item->setToolTip(Values[Column]); } else table_->setItem(Row, Column, Cell(Values[Column]));
        }
    }
}
