#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QStylePainter>

namespace hc::search
{
    using namespace settingsUi;

    void SettingsDialog::set(QString Page,QString Field,QJsonValue Value)
    {
        auto Values = page(Page);
        Values[Field] = Value;
        draft_.pages_[Page] = Values;
    }

    QComboBox* SettingsDialog::choice(QWidget* Parent,QString Page,QString Key,QString Title,int Y,int Width,
        const QList<QPair<QString,QString>>& Items)
    {
        Field(Parent,Y,Title);
        auto* Box = Combo(Parent,Key,{193,Y,Width,32},Items,page(Page)[Key].toString());
        Box->setAccessibleName(Title);
        connect(Box,&QComboBox::currentIndexChanged,this,[this,Box,Page,Key]{ set(Page,Key,Box->currentData().toString()); });
        return Box;
    }

    QCheckBox* SettingsDialog::check(QWidget* Parent,QString Page,QString Key,QString Title,int Y,int Height,bool Switch)
    {
        class Check final : public QCheckBox {
        public:
            using QCheckBox::QCheckBox;
            bool hitButton(const QPoint& Point) const override { return rect().contains(Point); }
            void paintEvent(QPaintEvent*) override
            {
                QStyleOptionButton Option;
                initStyleOption(&Option);
                QStylePainter P(this);
                if (width()==32) {
                    // HC 스위치의 트랙과 손잡이를 함께 시안의 32×16 영역에 맞춘다.
                    const auto Natural = sizeHint();
                    P.scale(32./(Natural.width()-4),16./(Natural.height()-4));
                    Option.rect = QRect(QPoint(-2,-2),Natural);
                } else Option.rect.setHeight(20);
                P.drawControl(QStyle::CE_CheckBox,Option);
            }
        };
        auto* Box = new Check(Parent);
        Box->setObjectName(Key);
        Box->setAccessibleName(Title);
        Box->setToolTip(Title);
        Box->setChecked(page(Page)[Key].toBool());
        if (Switch) {
            Field(Parent,Y,Title);
            fm::style::setSwitch(Box);
            Box->setGeometry(193,Y+8,32,16);
        } else {
            const int Width = Parent->width()-210;
            Box->setGeometry(193,Y+(Height==32 ? 6 : 0),Width,Height==32 ? 20 : Height);
            auto* Caption = Label(Parent,Title,{217,Y,Width-24,Height});
            Caption->setAttribute(Qt::WA_TransparentForMouseEvents);
            Caption->setObjectName(Key+".label");
        }
        connect(Box,&QCheckBox::toggled,this,[this,Page,Key](bool Value){ set(Page,Key,Value); });
        return Box;
    }

    void SettingsDialog::generalPage(QWidget* Page)
    {
        auto* Start = Card(Page,"startup",tr("시작과 트레이"),{0,88,432,290});
        Start->setToolTip(tr("시작 프로그램 자동 실행 상주 로그온 로그인 Windows HKCU Run"));
        choice(Start,"general","open",tr("열 때"),57,222,{{"last",tr("마지막 검색어와 범위로")},{"new",tr("새 검색으로")}});
        auto* Stay = check(Start,"general","resident",tr("창을 닫으면 알림 영역에 남기"),97,40);
        auto* Login = check(Start,"general","logon",tr("Windows 에 로그온할 때 알림 영역으로 시작"),145,40);
        Label(Start,{}, {193,193,222,60},14,T::Danger)->setObjectName("loginError");
        Label(Start,tr("전역 단축키를 받으려면 알림 영역에 떠 있어야 해서 기본으로 켭니다. 로그온 시작은 HKCU Run 에 등록하고, HC 업데이트 전에 닫혔다가 끝난 뒤 다시 뜹니다."),
            {193,193,222,80},12,T::Fg2)->setObjectName("startHint");

        auto* Global = Card(Page,"hotkey",tr("전역 단축키"),{448,88,432,234});
        auto* On = check(Global,"general","globalEnabled",tr("사용"),57,32,true);
        Field(Global,97,tr("키"));
        auto* Key = new Strip(Global,"globalBox",32,[](QPainter& P,const Colors& C,QRect R){
            P.fillRect(R,C[T::Surface]);
            frame(P,R,C[T::Alt],C[T::Line]);
        });
        Key->setGeometry(145,97,183,32);
        Label(Key,tr("기본값"),{133,0,46,32},12,T::Fg3)->setObjectName("defaultKey");
        auto* Change = Button(Global,"changeGlobal",tr("바꾸기"),{336,97,79,32});
        Label(Global,tr("실패"),{17,157,160,20},15,T::Fg2)->setObjectName("keyFailed");
        auto* Warning = new Strip(Global,"keyWarning",16,[](QPainter& P,const Colors& C,QRect R){
            P.fillRect(R,C[T::Surface]);
            paintGlyph(&P,G::Warning,R,C[T::Danger]);
        });
        Warning->setGeometry(193,139,16,16);
        auto* Message = Label(Global,{}, {217,137,198,60},14,T::Danger);
        Message->setObjectName("keyError");
        Message->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        Message->setAttribute(Qt::WA_TransparentForMouseEvents,false);
        Label(Global,tr("어느 창에서나 검색 창을 엽니다. HC 안에서는 Alt+F7 로 현재 폴더를 범위로 열 수도 있습니다. 다른 프로그램이 먼저 잡고 있으면 등록하지 못했다고 알립니다."),
            {193,137,222,80},12,T::Fg2)->setObjectName("globalHint");
        connect(Change,&QAbstractButton::clicked,this,[this] {
            find_->clear();
            SelectPage("keys");
            keySearch_->clear();
            editKey(0,0);
        });
        connect(Stay,&QCheckBox::toggled,this,[Login,On](bool Enabled) {
            if (!Enabled) {
                Login->setChecked(false);
                On->setChecked(false);
            }
            Login->setEnabled(Enabled);
        });
        Login->setEnabled(Stay->isChecked());
        connect(On,&QCheckBox::toggled,this,[this,Stay](bool Enabled){
            if (!Enabled) return;
            Stay->setChecked(true);
            if (page("keys")["global"].toString().isEmpty()) {
                find_->clear();
                SelectPage("keys");
                editKey(0,0);
            }
        });

        auto* Hc = Card(Page,"hc",tr("HC 연동"),{0,394,880,226});
        choice(Hc,"general","hcScope",tr("HC 에서 열 때"),57,320,{{"current",tr("HC 현재 폴더를 범위로")},{"default",tr("기본 범위로")}});
        Chips(Hc,{"Alt+F7"})->setGeometry(509,57,90,32);
        choice(Hc,"general","location",tr("원본 위치 열기"),97,320,
            {{"hc",tr("HC 창에서 (없으면 새 HC 창)")},{"explorer",tr("Windows 탐색기에서")}});
        choice(Hc,"general","send",tr("HC 패널로 보내기"),137,320,{{"activeNewTab",tr("활성 패널의 새 탭")},{"active",tr("활성 패널의 현재 탭")}});
        Label(Hc,tr("열려 있는 HC 창 가운데 가장 최근에 쓴 창의 새 탭으로 보내고, HC 가 없으면 새 창으로 엽니다. HC 의 ‘창 하나만 실행’ 설정과 상관없이 동작합니다(결정 11)."),
            {193,177,670,32},12,T::Fg2);
        updateGeneral();
    }

    void SettingsDialog::updateGeneral()
    {
        auto* Root = pages_["general"];
        const auto Item = [Root](QString Name){ return Root->findChild<QWidget*>(Name); };
        const bool Key = failure_.error_==SettingsResult::Hotkey;
        const bool Login = failure_.error_==SettingsResult::Logon;
        Item("startup")->resize(432,Login ? 358 : 290);
        Item("hotkey")->resize(432,Key ? 302 : 234);
        Item("hc")->move(0,Login ? 462 : Key ? 406 : 394);
        Item("startHint")->move(193,Login ? 261 : 193);
        Item("globalHint")->move(193,Key ? 205 : 137);
        Item("keyFailed")->setVisible(Key);
        Item("keyWarning")->setVisible(Key);
        Item("keyError")->setVisible(Key);
        Item("loginError")->setVisible(Login);
        auto* Message = Root->findChild<QLabel*>("keyError");
        Message->setText(Key ? failure_.message_ : QString());
        Message->setToolTip(Message->text());
        Root->findChild<QLabel*>("loginError")->setText(Login ? failure_.message_ : QString());
        auto* Box = Item("globalBox");
        delete Box->findChild<QWidget*>("globalKey");
        const auto Value = page("keys")["global"].toString();
        const bool Default = Value==defaults::search::Settings()["keys"].toObject()["global"].toString();
        Item("defaultKey")->setVisible(Default);
        auto* Cap = Chips(Box,{PrettyKey(Value)});
        Cap->setObjectName("globalKey");
        Cap->setGeometry(-8,0,Default ? 139 : 191,32);
        Cap->show();
        Box->setToolTip(Value);
    }
}
