#pragma once

/// 고유 라이브러리
#include "UniqueLibs/qtMessageDialog.hpp"

namespace hc::remote::peer::ui
{
using fm::style::Token;
using hc::ui::MessageDialog;
namespace glyph = fm::ui::glyph;

inline QLabel* label(QString Text = {}, int Size = 15, Token Tone = Token::Fg)
{
    auto* L = new QLabel;
    L->setTextFormat(Qt::PlainText);
    L->setText(Text);
    L->setFont(fm::style::pixelFont(L->font(), Size));
    auto Palette = L->palette();
    Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(L)[Tone]);
    L->setPalette(Palette);
    return L;
}

inline QDialog* dialog(QWidget* Parent, QString Title)
{
    auto* D = new QDialog(Parent ? Parent->window() : nullptr);
    D->setWindowModality(Qt::WindowModal);
    D->setWindowTitle(Title);
    auto* Rows = new QVBoxLayout(D);
    Rows->setSpacing(16);
    return D;
}

inline QHBoxLayout* frame(QDialog* D, QString Hint, glyph::Glyph Mark, int Height)
{
    auto* Footer = hc::ui::ApplyDialogFrame(D, hc::ui::DialogFrameOptions{{}, Hint, Mark, true, true, false, true});
    D->resize(640, Height);
    return Footer;
}

inline QDialog* fit(QDialog* D)
{
    if (D->fontMetrics().height() > 20) {
        // PC 이름이 긴 경우에도 창이 글자 확대 비율 이상으로 길어지지 않게 한다.
        const QFontMetrics Title(fm::style::pixelFont(D->font(), 20, QFont::Normal));
        const int Heading = Title.horizontalAdvance(D->windowTitle()) + 16 + 32 + 16 + 8 + hc::ui::DialogCaption::kButtonWidth + 2;
        const int Width = qMax(D->minimumSizeHint().width(), qBound(D->width(), Heading, D->width() * D->fontMetrics().height() / 20));
        D->resize(Width, qMax(D->height(), D->heightForWidth(Width)));
    }
    return D;
}

inline QPushButton* action(QHBoxLayout* Footer, QString Text, bool Main = false, bool Left = false)
{
    auto* B = new hc::ui::ConnectionButton(Text);
    B->setAccessibleName(Text.remove('&'));
    B->setAutoDefault(false);
    if (Left) Footer->insertWidget(0, B);
    else hc::ui::MoveToFooter(Footer, B, Main);
    return B;
}

inline QComboBox* scope()
{
    auto* Box = new QComboBox;
    Box->addItems({QObject::tr("보기만"), QObject::tr("파일 관리")});
    Box->setAccessibleName(QObject::tr("할 수 있는 일"));
    Box->setMinimumHeight(32);
    return Box;
}

inline QLabel* field(QGridLayout* Grid, int Row, QString Caption, QWidget* Control)
{
    auto* L = label(Caption, 15, Token::Fg2);
    L->setBuddy(Control);
    L->setMinimumWidth(128);
    Grid->addWidget(L, Row, 0);
    Grid->addWidget(Control, Row, 1);
    return L;
}
}
