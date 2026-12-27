#include "stdafx.h"
#include "settingsSearch.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/koreanSearchPattern.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/qtFieldPicker.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmwidgets/Card.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/SettingsWidgets.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QLoggingCategory>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcSettingsSearch, "hc.settings.search")

namespace hc::ui {
namespace {
using D = fm::ui::SettingsDelegate;

QString caption(QString Text)
{
    static const QRegularExpression Mnemonic(R"(\(&.\)|&)");
    return Text.remove(Mnemonic).simplified();
}

QString normalized(QString Text)
{
    static const QRegularExpression Separators(R"([\s·・,./()…:\-])");
    return caption(Text).toLower().remove(Separators);
}

QStringList aliases(const QString& Name)
{
    static const QList<QPair<QRegularExpression, QStringList>> Rules{
        {QRegularExpression("글꼴", QRegularExpression::CaseInsensitiveOption), {"font", "폰트", "typeface"}},
        {QRegularExpression("배율", QRegularExpression::CaseInsensitiveOption), {"dpi", "scale", "zoom", "확대"}},
        {QRegularExpression("테마|다크|라이트", QRegularExpression::CaseInsensitiveOption), {"theme", "dark", "light", "어둡게"}},
        {QRegularExpression("강조색", QRegularExpression::CaseInsensitiveOption), {"accent", "color", "색"}},
        {QRegularExpression("캐시", QRegularExpression::CaseInsensitiveOption), {"cache"}},
        {QRegularExpression("썸네일", QRegularExpression::CaseInsensitiveOption), {"thumbnail", "thumb"}},
        {QRegularExpression("단축|키보드|바로 가기 키", QRegularExpression::CaseInsensitiveOption), {"shortcut", "hotkey", "key"}},
        {QRegularExpression("Everything", QRegularExpression::CaseInsensitiveOption), {"에브리싱", "everything"}},
        {QRegularExpression("업데이트", QRegularExpression::CaseInsensitiveOption), {"update", "버전"}},
        {QRegularExpression("관리자|권한", QRegularExpression::CaseInsensitiveOption), {"admin", "uac", "elevation", "권한 상승"}},
        {QRegularExpression("비밀번호|암호", QRegularExpression::CaseInsensitiveOption), {"password"}},
        {QRegularExpression("플러그인", QRegularExpression::CaseInsensitiveOption), {"plugin", "wcx", "wdx", "wlx", "wfx"}},
        {QRegularExpression("복사", QRegularExpression::CaseInsensitiveOption), {"copy"}},
        {QRegularExpression("이동", QRegularExpression::CaseInsensitiveOption), {"move"}},
        {QRegularExpression("휴지통", QRegularExpression::CaseInsensitiveOption), {"recycle", "trash", "복원", "restore", "$recycle.bin"}},
        {QRegularExpression("숨김|숨긴", QRegularExpression::CaseInsensitiveOption), {"hidden"}},
        {QRegularExpression("정렬", QRegularExpression::CaseInsensitiveOption), {"sort"}},
        {QRegularExpression("색인", QRegularExpression::CaseInsensitiveOption), {"index", "indexer"}},
        {QRegularExpression("메뉴", QRegularExpression::CaseInsensitiveOption), {"menu"}},
        {QRegularExpression("탭", QRegularExpression::CaseInsensitiveOption), {"tab"}},
        {QRegularExpression("단독 모드", QRegularExpression::CaseInsensitiveOption), {"solo", "single panel", "한 패널"}},
        {QRegularExpression("전체 화면", QRegularExpression::CaseInsensitiveOption), {"fullscreen", "full screen"}},
        {QRegularExpression("오디오|소리|재생", QRegularExpression::CaseInsensitiveOption), {"audio", "sound", "play"}},
        {QRegularExpression("동영상|영상|대표 장면|디코딩", QRegularExpression::CaseInsensitiveOption), {"video", "movie", "동영상", "동영상 재생"}},
        {QRegularExpression("자막", QRegularExpression::CaseInsensitiveOption), {"subtitle", "srt", "smi", "ass", "vtt"}},
        {QRegularExpression("PIP", QRegularExpression::CaseInsensitiveOption), {"작은 창", "화면 속 화면", "picture in picture"}},
        {QRegularExpression("프로세스", QRegularExpression::CaseInsensitiveOption), {"process", "task manager"}},
        {QRegularExpression("서비스", QRegularExpression::CaseInsensitiveOption), {"service"}},
        {QRegularExpression("명령줄", QRegularExpression::CaseInsensitiveOption), {"command line", "cmd"}},
        {QRegularExpression("미리 ?보기", QRegularExpression::CaseInsensitiveOption), {"preview"}},
        {QRegularExpression("색상|색$", QRegularExpression::CaseInsensitiveOption), {"color", "colour"}},
        {QRegularExpression("아이콘", QRegularExpression::CaseInsensitiveOption), {"icon"}},
        {QRegularExpression("열", QRegularExpression::CaseInsensitiveOption), {"column"}},
        {QRegularExpression("행 밀도|밀도", QRegularExpression::CaseInsensitiveOption), {"density", "compact"}},
        {QRegularExpression("시작", QRegularExpression::CaseInsensitiveOption), {"startup", "launch"}},
    };
    QStringList Result;
    for (const auto& Rule : Rules)
        if (Rule.first.match(Name).hasMatch()) Result += Rule.second;
    Result.removeDuplicates();
    return Result;
}

// 비활성 탭은 스택이 숨겼을 뿐이다. 그 안에서 명시적으로 감춘 이전 UI는 제외한다.
bool indexable(QWidget* Widget, QWidget* Page)
{
    for (auto* Child = Widget; Child && Child != Page; Child = Child->parentWidget()) {
        auto* Parent = Child->parentWidget();
        auto* Stack = qobject_cast<QStackedWidget*>(Parent);
        if (Child->isWindow() || (Child->isHidden() && !(Stack && Stack->indexOf(Child) >= 0 && Stack->currentWidget() != Child))) return false;
        if (qobject_cast<QAbstractItemView*>(Parent) || qobject_cast<QTabBar*>(Parent) || qobject_cast<QComboBox*>(Parent) ||
            qobject_cast<QAbstractSpinBox*>(Parent) || qobject_cast<fm::ui::SegmentedControl*>(Parent) ||
            Parent->property("hc.settings.choices").isValid() || Parent->property("hc.fileGrid").toBool()) return false;
    }
    return true;
}

QList<QPair<QStackedWidget*, int>> stacks(QWidget* Widget, QWidget* Page)
{
    QList<QPair<QStackedWidget*, int>> Result;
    for (auto* Child = Widget; Child && Child != Page; Child = Child->parentWidget()) {
        if (auto* Stack = qobject_cast<QStackedWidget*>(Child->parentWidget()); Stack && Stack->indexOf(Child) >= 0)
            Result.prepend({Stack, Stack->indexOf(Child)});
    }
    return Result;
}
}

void SettingsSearch::buildIndex()
{
    for (int Row = 0; Row < navigation_->count(); ++Row) {
        auto* Nav = navigation_->item(Row);
        if (!Nav->data(Qt::UserRole).isValid()) continue;
        const int PageIndex = Nav->data(Qt::UserRole).toInt();
        auto* Page = stack_->widget(PageIndex);
        const auto Widgets = Page->findChildren<QWidget*>();
        QHash<QWidget*, QLabel*> Labels;
        QSet<QLabel*> Captions;
        for (auto* Label : Page->findChildren<QLabel*>()) {
            if (Label->buddy()) { Labels.insert(Label->buddy(), Label); Captions.insert(Label); }
        }
        for (auto* Form : Page->findChildren<QFormLayout*>()) {
            for (int I = 0; I < Form->rowCount(); ++I) {
                auto* Field = Form->itemAt(I, QFormLayout::FieldRole);
                if (!Field) continue;
                auto* Label = qobject_cast<QLabel*>(Field->widget() ? Form->labelForField(Field->widget()) : Form->labelForField(Field->layout()));
                if (!Label) continue;
                auto* Target = Field->widget();
                if (!Target && Field->layout() && Field->layout()->count()) Target = Field->layout()->itemAt(0)->widget();
                if (Target) { Labels.insert(Target, Label); Captions.insert(Label); }
            }
        }
        for (auto* Widget : Widgets) {
            if (Widget->property("hc.settings.skipIndex").toBool() || !indexable(Widget, Page) || qobject_cast<fm::ui::DialogHeader*>(Widget) ||
                qobject_cast<QSplitterHandle*>(Widget) || qobject_cast<QScrollBar*>(Widget)) continue;
            Entry Item;
            Item.target_ = Widget;
            Item.page_ = PageIndex;
            Item.tip_ = Widget->toolTip();
            if (auto* Label = Labels.value(Widget)) {
                Item.name_ = Label->text();
                if (Item.tip_.isEmpty()) Item.tip_ = Label->toolTip();
            }
            if (Item.name_.isEmpty()) Item.name_ = Widget->accessibleName();
            if (auto* Label = qobject_cast<QLabel*>(Widget)) {
                if (Captions.contains(Label)) continue;
                Item.name_ = Label->text();
                if (Label->textFormat() == Qt::RichText || (Label->textFormat() == Qt::AutoText && Qt::mightBeRichText(Item.name_)))
                    Item.name_ = QTextDocumentFragment::fromHtml(Item.name_).toPlainText();
                Item.kind_ = Kind::Note;
            } else if (auto* Button = qobject_cast<QAbstractButton*>(Widget)) {
                if (!Button->text().isEmpty() && !Labels.contains(Widget) && (Item.name_.isEmpty() || !qobject_cast<QToolButton*>(Button)))
                    Item.name_ = Button->text();
                if (!Button->isCheckable()) Item.kind_ = Kind::Button;
                if (auto* Tool = qobject_cast<QToolButton*>(Widget); Tool && Tool->menu())
                    for (auto* Action : Tool->menu()->actions()) Item.choices_.append(caption(Action->text()));
                if (auto* Push = qobject_cast<QPushButton*>(Widget); Push && Push->menu())
                    for (auto* Action : Push->menu()->actions()) Item.choices_.append(caption(Action->text()));
            } else if (auto* Combo = qobject_cast<QComboBox*>(Widget)) {
                // 필드 공급자의 행 목록은 페이지의 자체 검색으로 찾는다.
                if (Combo->objectName() != "hc.columns.field" && Combo->objectName() != "hc.columns.sortField")
                    for (int I = 0; I < Combo->count(); ++I) Item.choices_.append(caption(Combo->itemText(I)));
                Item.choices_.append(Combo->placeholderText());
                if (Item.name_.isEmpty()) Item.name_ = Combo->placeholderText();
            } else if (auto* Edit = qobject_cast<QLineEdit*>(Widget)) {
                Item.choices_.append(Edit->placeholderText());
                if (Item.name_.isEmpty()) Item.name_ = Edit->placeholderText();
            } else if (auto* Segments = qobject_cast<fm::ui::SegmentedControl*>(Widget)) {
                Item.choices_ = Segments->items();
            } else if (Widget->property("hc.settings.choices").isValid()) {
                Item.choices_ = Widget->property("hc.settings.choices").toStringList();
            } else if (auto* View = qobject_cast<QAbstractItemView*>(Widget)) {
                if (View->model() && !qobject_cast<QListView*>(View)) {
                    QStringList Titles;
                    for (int I = 0; I < View->model()->columnCount(); ++I) {
                        const auto Title = View->model()->headerData(I, Qt::Horizontal).toString();
                        if (!Title.isEmpty() && !Title.toInt()) Titles.append(Title);
                    }
                    if (Item.name_.isEmpty()) Item.name_ = Titles.join(tr(" · "));
                    else Item.choices_ = Titles;
                }
            }
            Item.name_ = caption(Item.name_);
            // 접근성 이름이 없는 목록도 카드의 제목으로 이동할 수 있다.
            if (Item.name_.isEmpty() && qobject_cast<QAbstractItemView*>(Widget)) {
                for (auto* Parent = Widget->parentWidget(); Parent && Parent != Page; Parent = Parent->parentWidget()) {
                    if (auto* Card = qobject_cast<fm::ui::Card*>(Parent)) Item.name_ = caption(Card->title());
                    if (auto* Group = qobject_cast<QGroupBox*>(Parent)) Item.name_ = caption(Group->title());
                    if (!Item.name_.isEmpty()) break;
                }
            }
            if (Item.name_.isEmpty() || Item.name_ == "●" || Item.name_ == "—") continue;
            QStringList Path{Nav->text()};
            for (const auto& [Stack, Index] : stacks(Widget, Page))
                if (auto* Tabs = qobject_cast<QTabWidget*>(Stack->parentWidget())) Path.append(caption(Tabs->tabText(Index)));
            for (auto* Ancestor = Widget->parentWidget(); Ancestor && Ancestor != Page; Ancestor = Ancestor->parentWidget()) {
                QString Title;
                if (auto* Group = qobject_cast<QGroupBox*>(Ancestor)) Title = Group->title();
                if (auto* Card = qobject_cast<fm::ui::Card*>(Ancestor)) Title = Card->title();
                if (!Title.isEmpty()) { Path.append(caption(Title)); break; }
            }
            Item.path_ = Path.join(tr(" › "));
            Item.aliases_ = aliases(Item.name_);
            if (Nav->text() == "Git") Item.aliases_.append(QStringList{"git", tr("깃"), tr("커밋")});
            // 다른 페이지의 재생·음량 항목에는 오디오 도구 별칭을 붙이지 않는다.
            if (Widget->objectName() == "hc.settings.audio.openInternally")
                Item.aliases_.append(tr("오디오 미리 듣기"));
            if (Widget->objectName() == "hc.settings.audio.normalize")
                Item.aliases_.append(QStringList{tr("음량 평준화"), tr("노멀라이즈"), "normalize", "loudness"});
            Item.aliases_.append(Widget->property("hc.settings.aliases").toStringList());
            entries_.append(std::move(Item));
        }
    }
}

QStringList SettingsSearch::IndexedNames() const
{
    QStringList Names;
    for (const auto& Item : entries_) Names << Item.name_;
    return Names;
}

QList<SettingsSearch::Hit> SettingsSearch::find(const QString& Text, int Composing) const
{
    const auto Query = normalized(Text);
    QList<Hit> Hits;
    if (Query.isEmpty()) return Hits;
    static const QRegularExpression Jamo("[ㄱ-ㅎᄀ-ᄒ]");
    const bool Korean = Composing >= 0 || Query.contains(Jamo);
    const QRegularExpression Pattern(Korean ? quickfind::KoreanSearchPattern(Query, {}, Composing) : QString{});
    const auto Matching = [&](const QStringList& Values) {
        for (const auto& Value : Values)
            if (normalized(Value).contains(Query)) return Value;
        return QString{};
    };
    for (int I = 0; I < entries_.size(); ++I) {
        const auto& Item = entries_[I];
        if (!Item.target_) continue;
        const auto Name = normalized(Item.name_);
        Hit Match{I, 0};
        int Start = Name.indexOf(Query), Length = Query.size();
        // A page devoted to the exact query (e.g. 글꼴) precedes a homonymous
        // field on another page, such as the terminal font in connection settings.
        if (Start >= 0) Match.score_ = normalized(Item.path_.section(" › ", 0, 0)) == Query
            ? (Start ? 105 : 110) : (Start ? 80 : 100);
        else if (const auto Result = Korean ? Pattern.match(Name) : QRegularExpressionMatch{}; Korean && Result.hasMatch()) {
            Match.score_ = 70; Match.reason_ = tr("초성");
            Start = Result.capturedStart(); Length = Result.capturedLength();
        } else if (const auto Alias = Matching(Item.aliases_); !Alias.isEmpty()) {
            Match.score_ = 60; Match.reason_ = tr("별칭 · %1").arg(Alias);
        } else if (const auto Choice = Matching(Item.choices_); !Choice.isEmpty()) {
            Match.score_ = 50; Match.reason_ = tr("선택지 · %1").arg(Choice);
        } else if (normalized(Item.tip_).contains(Query)) {
            Match.score_ = 35; Match.reason_ = tr("설명");
        } else if (normalized(Item.path_).contains(Query)) {
            Match.score_ = 20; Match.reason_ = tr("위치");
        } else continue;
        if (Item.kind_ == Kind::Note) { Match.score_ -= 45; Match.reason_ = tr("안내문"); }
        if (Start >= 0) {
            // 공백과 구두점을 뺀 위치를 실제 표시 문자열의 위치로 돌린다.
            for (int At = 0, N = 0; At < Item.name_.size(); ++At) {
                if (normalized(Item.name_.mid(At, 1)).isEmpty()) continue;
                if (N == Start) Match.start_ = At;
                if (++N == Start + Length) { Match.length_ = At - Match.start_ + 1; break; }
            }
        }
        Hits.append(Match);
    }
    std::stable_sort(Hits.begin(), Hits.end(), [](const Hit& A, const Hit& B) { return A.score_ > B.score_; });
    return Hits;
}

SettingsSearch::SettingsSearch(QStackedWidget* Stack, QListWidget* Navigation, QLineEdit* Search, QLabel* Count)
    : QWidget(Stack), stack_(Stack), navigation_(Navigation), search_(Search), count_(Count)
{
    setObjectName("hc.settings.searchResults");
    auto* Rows = new QVBoxLayout(this);
    header_ = new fm::ui::DialogHeader(this);
    Rows->addWidget(header_);
    results_ = new QListWidget(this);
    results_->setObjectName("hc.settings.hits");
    results_->setItemDelegate(new D(D::Results, results_));
    results_->setFrameShape(QFrame::NoFrame);
    results_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    results_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    results_->setMouseTracking(true);
    Rows->addWidget(results_, 1);
    empty_ = new QWidget(this); empty_->setObjectName("hc.settings.noMatches");
    auto* EmptyRows = new QVBoxLayout(empty_); EmptyRows->addStretch();
    EmptyRows->addWidget(new QLabel(tr("일치하는 설정 항목이 없습니다."), empty_), 0, Qt::AlignCenter);
    auto* Hint = new QLabel(tr("초성(ㄱㄲ), 영문 별칭(font · dpi · theme)으로도 찾을 수 있습니다."), empty_);
    Hint->setWordWrap(true); EmptyRows->addWidget(Hint, 0, Qt::AlignCenter); EmptyRows->addStretch();
    Rows->addWidget(empty_, 1);
    const auto Refresh = [Hint, Count] {
        for (auto* Label : {Hint, Count}) {
            auto Palette = Label->palette();
            Palette.setColor(QPalette::WindowText, fm::style::ThemeManager::instance().colors()[fm::style::Token::Fg3]);
            Label->setPalette(Palette);
        }
        Count->setFont(fm::style::pixelFont(QFont(), 12));
    };
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, Refresh);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, Refresh);
    Refresh(); Count->hide();
    Stack->addWidget(this);
    Navigation->installEventFilter(this);
    Navigation->viewport()->installEventFilter(this);
    Search->installEventFilter(this);
    connect(Search, &QLineEdit::textChanged, this, [this](const QString& Text) { updateResults(Text); });
    connect(results_, &QListWidget::itemClicked, this, &SettingsSearch::activate);
    connect(results_, &QListWidget::itemActivated, this, &SettingsSearch::activate);
    escape_ = new QShortcut(hc::defaults::SettingsClearSearchShortcut<QKeySequence>(), Stack);
    escape_->setEnabled(false);
    connect(escape_, &QShortcut::activated, this, [this] { search_->clear(); if (escape_->isEnabled()) updateResults({}); search_->setFocus(); });
}

void SettingsSearch::updateResults(const QString& Text, int Composing)
{
    const bool Active = !Text.trimmed().isEmpty();
    if (Active && entries_.isEmpty()) buildIndex();
    const auto Hits = find(Text, Composing);
    QList<int> Order;
    QHash<int, QList<Hit>> Groups;
    for (const auto& Match : Hits) {
        const int Page = entries_[Match.index_].page_;
        if (!Groups.contains(Page)) Order.append(Page);
        Groups[Page].append(Match);
    }
    escape_->setEnabled(Active);
    count_->setVisible(Active);
    count_->setText(tr("%1개 항목 일치").arg(Hits.size()));
    QHash<int, QPair<QString, QString>> Titles;
    const QSignalBlocker Block(navigation_);
    if (Active) {
        if (!previous_) previous_ = stack_->currentWidget();
        navigation_->setCurrentRow(-1);
    }
    QListWidgetItem* Category = nullptr;
    int Sum = 0;
    const auto Show = [Active](QListWidgetItem* Item, int N) {
        if (!Item) return;
        Item->setHidden(Active && !N);
        Item->setData(D::Count, Active ? QVariant(N) : Item->data(NoticeRole));
    };
    for (int I = 0; I < navigation_->count(); ++I) {
        auto* Item = navigation_->item(I);
        if (Item->data(D::Heading).toBool()) { Show(Category, Sum); Category = Item; Sum = 0; continue; }
        const int Page = Item->data(Qt::UserRole).toInt();
        Titles.insert(Page, {Item->text(), Category->text()});
        const int N = Groups.value(Page).size();
        Show(Item, N); Sum += N;
    }
    Show(Category, Sum);
    results_->clear();
    if (!Active) {
        if (previous_) { auto* Page = previous_.data(); previous_.clear(); SelectPage(Page); }
        return;
    }
    header_->setTitle(tr("‘%1’ 검색 결과").arg(Text));
    header_->setSubtitle(tr("%1개 항목 · %2개 페이지 — ↑↓ 로 고르고 Enter 로 이동, Esc 로 검색 닫기").arg(Hits.size()).arg(Order.size()));
    results_->setVisible(!Hits.isEmpty()); empty_->setVisible(Hits.isEmpty());
    for (const int Page : Order) {
        const auto Title = Titles.value(Page);
        auto* Heading = new QListWidgetItem(Title.first, results_);
        Heading->setFlags(Qt::ItemIsEnabled);
        Heading->setData(D::Heading, true); Heading->setData(D::Path, Title.second);
        Heading->setData(D::Link, tr("페이지 열기 →")); Heading->setData(Qt::UserRole, Page);
        for (const auto& Match : std::as_const(Groups[Page])) {
            const auto& Item = entries_[Match.index_];
            auto* Row = new QListWidgetItem(Item.name_, results_);
            Row->setData(Qt::UserRole, Match.index_); Row->setData(D::Path, Item.path_);
            Row->setData(D::Reason, Match.reason_); Row->setData(D::MatchStart, Match.start_);
            Row->setData(D::MatchLength, Match.length_);
            Row->setToolTip(Item.name_ + '\n' + Item.path_ + '\n' + Match.reason_);
        }
        results_->item(results_->count() - 1)->setData(D::Last, true);
    }
    stack_->setCurrentWidget(this);
    results_->setCurrentRow(Hits.isEmpty() ? -1 : 1);
    results_->scrollToTop();
    navigation_->scrollToTop();
}

void SettingsSearch::SelectPage(QWidget* Page)
{
    if (!Page || Page == this) return;
    if (previous_) {
        previous_.clear();
        search_->clear();
        if (escape_->isEnabled()) updateResults({});
    }
    const int Index = stack_->indexOf(Page);
    const QSignalBlocker Block(navigation_);
    for (int Row = 0; Row < navigation_->count(); ++Row) {
        const auto Value = navigation_->item(Row)->data(Qt::UserRole);
        if (Value.isValid() && Value.toInt() == Index) {
            navigation_->setCurrentRow(Row);
            stack_->setCurrentWidget(Page);
            return;
        }
    }
}

void SettingsSearch::Reveal(QWidget* Target)
{
    if (!Target) return;
    auto* Page = Target;
    while (Page && Page->parentWidget() != stack_) Page = Page->parentWidget();
    if (!Page) return;
    SelectPage(Page);
    for (const auto& [Stack, Index] : stacks(Target, Page)) {
        if (auto* Tabs = qobject_cast<QTabWidget*>(Stack->parentWidget())) Tabs->setCurrentIndex(Index);
        else Stack->setCurrentIndex(Index);
    }
    for (auto* Parent = Target->parentWidget(); Parent; Parent = Parent->parentWidget()) {
        if (auto* Scroll = qobject_cast<QScrollArea*>(Parent)) Scroll->ensureWidgetVisible(Target);
        if (Parent == Page) break;
    }
    fm::ui::highlightSetting(Target);
    if (Target->isEnabled() && (Target->focusPolicy() != Qt::NoFocus || Target->focusProxy())) Target->setFocus(Qt::ShortcutFocusReason);
}

void SettingsSearch::filterPage(QWidget* Page, const QString& Query)
{
    // 자체 필터 결과가 비어 있으면 검색 전의 전체 목록으로 돌아간다.
    if (auto* Edit = Page->findChild<QLineEdit*>("hc.keys.search")) {
        Edit->setText(Query);
        auto* Commands = Page->findChild<QTableWidget*>("hc.keys.commands");
        for (int Row = 0; Row < Commands->rowCount(); ++Row) if (!Commands->isRowHidden(Row)) return;
        Edit->clear();
    } else if (auto* Edit = Page->findChild<QLineEdit*>("hc.theme.search")) {
        Edit->setText(Query);
        auto* Tree = Page->findChild<QTreeWidget*>("hc.theme.tokenTree");
        for (int Row = 0; Row < Tree->topLevelItemCount(); ++Row) if (!Tree->topLevelItem(Row)->isHidden()) return;
        Edit->clear();
    } else if (auto* Edit = Page->findChild<QLineEdit*>("pluginSearch")) {
        Edit->setText(Query);
        if (!Page->findChild<QTreeWidget*>("pluginCatalog")->topLevelItemCount()) Edit->clear();
    } else if (auto* Edit = Page->findChild<QLineEdit*>("hc.columns.search")) {
        Edit->setText(Query);
        // 복합 템플릿과 현재 선택 보존용 임시 항목은 검색에 일치한 필드가 아니다.
        auto* Fields = Page->findChild<QComboBox*>("hc.columns.field");
        for (int I = 0; I < Fields->count(); ++I)
            if (Fields->itemData(I, columns::FieldProviderRole).isValid()) return;
        Edit->clear();
    }
}

void SettingsSearch::activate(QListWidgetItem* Item)
{
    if (!Item) return;
    const auto Text = search_->text().trimmed();
    const int Index = Item->data(Qt::UserRole).toInt();
    if (Item->data(D::Heading).toBool()) {
        auto* Page = stack_->widget(Index);
        SelectPage(Page); filterPage(Page, Text);
    } else {
        const auto& Entry = entries_[Index];
        Reveal(Entry.target_);
        filterPage(stack_->widget(Entry.page_), Text);
    }
}

bool SettingsSearch::eventFilter(QObject* Object, QEvent* Event)
{
    if (Object == navigation_->viewport() && (Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::MouseButtonDblClick)) {
        auto* Row = navigation_->itemAt(static_cast<QMouseEvent*>(Event)->pos());
        if (Row && Row->data(D::Heading).toBool()) return true;
    }
    if (Object == navigation_ && Event->type() == QEvent::FontChange) {
        // 목록이 FontChange를 처리하고 범주 머리글 배율까지 바뀐 뒤 실제 행을 다시 잰다.
        QTimer::singleShot(0, this, [this] {
            navigation_->doItemsLayout();
            navigation_->parentWidget()->setFixedWidth(qBound(210, navigation_->sizeHintForColumn(0), 260));
            if (auto* Current = navigation_->currentItem()) navigation_->scrollToItem(Current);
            results_->doItemsLayout();
        });
    }
    if (Object == search_ && Event->type() == QEvent::InputMethod) {
        const auto* Input = static_cast<QInputMethodEvent*>(Event);
        const auto Preedit = Input->preeditString();
        // 조합 문자열은 textChanged에 들어오지 않는다. 커밋 처리가 끝난 뒤 현재 커서에 끼운다.
        QTimer::singleShot(0, this, [this, Preedit] {
            if (!search_->hasFocus()) return;
            auto Text = search_->text();
            const auto At = search_->cursorPosition();
            Text.insert(At, Preedit);
            updateResults(Text, Preedit.isEmpty() ? -1 : int(normalized(Text.left(At + Preedit.size())).size()) - 1);
        });
    }
    if (Event->type() != QEvent::KeyPress) return false;
    const auto Key = static_cast<QKeyEvent*>(Event)->key();
    if (Object == search_ && escape_->isEnabled()) {
        if (Key == Qt::Key_Enter || Key == Qt::Key_Return) { activate(results_->currentItem()); return true; }
        if (Key != Qt::Key_Up && Key != Qt::Key_Down) return false;
        const int Step = Key == Qt::Key_Down ? 1 : -1;
        for (int I = results_->currentRow() + Step; I >= 0 && I < results_->count(); I += Step) {
            if (!results_->item(I)->data(D::Heading).toBool()) { results_->setCurrentRow(I); break; }
        }
        return true;
    }
    if (Object != navigation_) return false;
    const bool Back = Key == Qt::Key_Up || Key == Qt::Key_PageUp || Key == Qt::Key_End;
    if (!Back && Key != Qt::Key_Down && Key != Qt::Key_PageDown && Key != Qt::Key_Home) return false;
    const int Step = Back ? -1 : 1;
    const int Start = Key == Qt::Key_Home ? -1 : Key == Qt::Key_End ? navigation_->count() : navigation_->currentRow();
    const bool Page = Key == Qt::Key_PageUp || Key == Qt::Key_PageDown;
    int Last = -1, Height = 0;
    for (int I = Start + Step; I >= 0 && I < navigation_->count(); I += Step) {
        auto* Item = navigation_->item(I);
        if (Item->isHidden()) continue;
        Height += navigation_->sizeHintForRow(I);
        if (Item->data(D::Heading).toBool()) continue;
        Last = I;
        if (!Page || Height >= navigation_->viewport()->height()) break;
    }
    if (Last >= 0) navigation_->setCurrentRow(Last);
    return true;
}
}
