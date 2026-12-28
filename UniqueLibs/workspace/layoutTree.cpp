#include "stdafx.h"
#include "layoutTree.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QJsonArray>
#include <QSet>
#include <algorithm>
#include <numeric>

namespace hc::workspace {
namespace {
using Node = LayoutNode;
using MinimumOf = PanelLayout::MinimumOf;

void collect(const Node& N, QStringList& Result) {
    if (N.IsLeaf()) Result.append(N.panel_);
    for (const auto& Child : N.children_) collect(Child, Result);
}

void normalize(Node& N) {
    const double Total = std::accumulate(N.ratio_.cbegin(), N.ratio_.cend(), 0.);
    if (!qFuzzyCompare(Total, 1.))
        for (auto& Weight : N.ratio_) Weight /= Total;
}

// 자식 하나가 남은 가지를 없애면 그 아래 가지가 부모와 같은 방향이 될 수 있다.
void flatten(Node& N) {
    for (int I = int(N.children_.size()) - 1; I >= 0; --I) {
        if (N.children_.at(I).IsLeaf() || N.children_.at(I).orientation_ != N.orientation_) continue;
        const auto Branch = N.children_.takeAt(I);
        const double Weight = N.ratio_.takeAt(I);
        for (int J = 0; J < Branch.children_.size(); ++J) {
            N.children_.insert(I + J, Branch.children_[J]);
            N.ratio_.insert(I + J, Weight * Branch.ratio_[J]);
        }
    }
    normalize(N);
}

QJsonObject encodeNode(const Node& N) {
    if (N.IsLeaf()) return {{"panel", N.panel_}};
    QJsonArray Children, Ratio;
    for (const auto& Child : N.children_) Children.append(encodeNode(Child));
    for (const auto Weight : N.ratio_) Ratio.append(Weight);
    return {{"orientation", N.orientation_ == Qt::Horizontal ? "horizontal" : "vertical"},
            {"children", Children}, {"ratio", Ratio}};
}

bool readNode(const QJsonObject& Object, Node& N, QSet<QString>& Left, int Depth) {
    if (Object.contains("panel")) {
        N.panel_ = Object["panel"].toString();
        return !Object.contains("children") && !Object.contains("ratio") && Left.remove(N.panel_);
    }
    if (Depth >= PanelLayout::MaxPanels - 1) return false;
    if (Object["orientation"] == "vertical") N.orientation_ = Qt::Vertical;
    else if (Object["orientation"] != "horizontal") return false;
    const auto Children = Object["children"].toArray(), Ratio = Object["ratio"].toArray();
    if (Children.size() < 2 || Children.size() > Left.size() || Ratio.size() != Children.size()) return false;
    for (int I = 0; I < Children.size(); ++I) {
        const double Weight = Ratio[I].toDouble();
        if (!(Weight > 0.) || !std::isfinite(Weight)) return false;
        N.ratio_.append(Weight);
        if (!readNode(Children[I].toObject(), N.children_.emplaceBack(), Left, Depth + 1)) return false;
    }
    flatten(N);
    return std::ranges::all_of(N.ratio_, [](double R) { return R > 0. && std::isfinite(R); });
}

int along(QSize Size, Qt::Orientation Axis) {
    return Axis == Qt::Horizontal ? Size.width() : Size.height();
}

QSize minimumSize(const Node& N, int Gap, const MinimumOf& Minimum) {
    if (N.IsLeaf()) return Minimum ? Minimum(N.panel_).expandedTo(QSize(0, 0)) : QSize(0, 0);
    const bool Vertical = N.orientation_ == Qt::Vertical;
    QSize Total(0, 0);
    for (const auto& Child : N.children_) {
        auto Size = minimumSize(Child, Gap, Minimum);
        if (Vertical) Size.transpose();
        Total.rwidth() += Size.width();
        Total.rheight() = std::max(Total.height(), Size.height());
    }
    Total.rwidth() += Gap * std::max(0, int(N.children_.size()) - 1);
    return Vertical ? Total.transposed() : Total;
}

// 최소 크기를 먼저 뺀 뒤 아직 움직일 수 있는 자식끼리만 비율을 다시 계산한다.
QVector<int> divide(const QVector<double>& Ratio, QVector<int> Limits, int Available) {
    QVector<int> Sizes(Ratio.size(), -1);
    if (std::accumulate(Limits.cbegin(), Limits.cend(), 0) > Available) Limits.fill(0);
    for (;;) {
        double Sum = 0;
        for (int I = 0; I < Ratio.size(); ++I) if (Sizes[I] < 0) Sum += Ratio[I];
        bool Fixed = false;
        for (int I = 0; I < Ratio.size(); ++I) {
            if (Sizes[I] >= 0 || Available * (Ratio[I] / Sum) >= Limits[I]) continue;
            Sizes[I] = Limits[I];
            Available -= Sizes[I];
            Fixed = true;
            break;
        }
        if (Fixed) continue;
        double Partial = 0;
        int Assigned = 0;
        for (int I = 0; I < Ratio.size(); ++I) {
            if (Sizes[I] >= 0) continue;
            Partial += Ratio[I];
            const int End = Partial == Sum ? Available : qRound(Available * (Partial / Sum));
            Sizes[I] = End - Assigned;
            Assigned = End;
        }
        return Sizes;
    }
}

void arrange(const Node& N, QRect Area, int Gap, const MinimumOf& Minimum,
             QVector<int>& Path, PanelLayout::Placement& Result) {
    if (N.IsLeaf()) {
        Result.panels_.insert(N.panel_, Area);
        return;
    }
    const int Count = int(N.children_.size());
    if (!Count) return;
    const bool Horizontal = N.orientation_ == Qt::Horizontal;
    const int Span = along(Area.size(), N.orientation_);
    const int Width = std::min(Gap, Span / (Count - 1));
    QVector<int> Limits;
    for (const auto& Child : N.children_) Limits.append(along(minimumSize(Child, Gap, Minimum), N.orientation_));
    const auto Sizes = divide(N.ratio_, Limits, Span - (Count - 1) * Width);
    int Offset = 0;
    const auto Slice = [&](int Size) {
        return Horizontal ? QRect(Area.x() + Offset, Area.y(), Size, Area.height())
                          : QRect(Area.x(), Area.y() + Offset, Area.width(), Size);
    };
    for (int I = 0; I < Count; ++I) {
        Path.append(I);
        arrange(N.children_[I], Slice(Sizes[I]), Gap, Minimum, Path, Result);
        Path.removeLast();
        Offset += Sizes[I];
        if (I + 1 < Count) {
            Result.handles_.append({Path, I, N.orientation_, Slice(Width)});
            Offset += Width;
        }
    }
}

Node* branch(Node& Root, const PanelLayout::Handle& Which) {
    auto* Current = &Root;
    for (int I : Which.path_) {
        if (I < 0 || I >= Current->children_.size()) return nullptr;
        Current = &Current->children_[I];
    }
    return Which.orientation_ == Current->orientation_ && Which.index_ >= 0 &&
           Which.index_ < Current->children_.size() - 1 ? Current : nullptr;
}

QRect bounds(const Node& N, const PanelLayout::Placement& Placed) {
    if (N.IsLeaf()) return Placed.panels_.value(N.panel_);
    QRect Result;
    for (const auto& Child : N.children_) Result |= bounds(Child, Placed);
    return Result;
}

bool split(Node& N, const QString& Id, Qt::Orientation Axis, bool Before, const QString& New) {
    if (N.IsLeaf()) {
        if (N.panel_ != Id) return false;
        N = {{}, Axis, {Node{Before ? New : Id}, Node{Before ? Id : New}}, {.5, .5}};
        return true;
    }
    for (auto& Child : N.children_) {
        if (!split(Child, Id, Axis, Before, New)) continue;
        flatten(N);
        return true;
    }
    return false;
}

bool removePanel(Node& N, const QString& Id) {
    for (int I = 0; I < N.children_.size(); ++I) {
        if (N.children_[I].panel_ == Id) {
            N.ratio_[I ? I - 1 : 1] += N.ratio_[I];
            N.children_.removeAt(I);
            N.ratio_.removeAt(I);
            if (N.children_.size() == 1) {
                auto Only = N.children_.takeFirst();
                N = std::move(Only);
            }
            return true;
        }
        if (removePanel(N.children_[I], Id)) {
            flatten(N);
            return true;
        }
    }
    return false;
}

void exchange(Node& N, const QString& A, const QString& B) {
    if (N.panel_ == A) N.panel_ = B;
    else if (N.panel_ == B) N.panel_ = A;
    for (auto& Child : N.children_) exchange(Child, A, B);
}

QString adjacent(const PanelLayout& Layout, const QString& Id, const QRect& Area,
                 std::optional<Edge> Where, QStringList Prefer) {
    if (!Layout.Contains(Id)) return {};
    const auto Boxes = Layout.Arrange(Area.isEmpty() ? QRect(0, 0, 1920, 1000) : Area, 0, {}).panels_;
    const auto A = Boxes.value(Id);
    Prefer.append(Layout.Ids());
    int Best = 0;
    QString Neighbor;
    for (const auto& Other : Prefer) {
        if (Id == Other || !Boxes.contains(Other)) continue;
        const auto B = Boxes.value(Other);
        int Length = 0;
        if ((!Where || *Where == Edge::Left) && B.right() + 1 == A.left()
            || (!Where || *Where == Edge::Right) && A.right() + 1 == B.left())
            Length = std::min(A.bottom(), B.bottom()) - std::max(A.top(), B.top()) + 1;
        else if ((!Where || *Where == Edge::Top) && B.bottom() + 1 == A.top()
                 || (!Where || *Where == Edge::Bottom) && A.bottom() + 1 == B.top())
            Length = std::min(A.right(), B.right()) - std::max(A.left(), B.left()) + 1;
        if (Length > Best) {
            Neighbor = Other;
            Best = Length;
        }
    }
    return Neighbor;
}
}

int PanelLayout::PresetCount(Preset Kind) {
    switch (Kind) {
    case Preset::One: return 1;
    case Preset::SideBySide: case Preset::NarrowWide: case Preset::Stacked: return 2;
    case Preset::OneAndTwo: return 3;
    case Preset::Four: return 4;
    }
    return 0;
}

PanelLayout PanelLayout::Make(Preset Kind, const QStringList& Ids) {
    PanelLayout Result;
    if (Ids.isEmpty() || Ids.size() != PresetCount(Kind) || Ids.contains(QString{}) ||
        QSet<QString>(Ids.begin(), Ids.end()).size() != Ids.size()) return Result;
    Result.root_.panel_ = Ids[0];
    if (Ids.size() >= 2) Result.Split(Ids[0], Kind == Preset::Stacked || Kind == Preset::Four ? Edge::Bottom : Edge::Right,
                                     Kind == Preset::Four ? Ids[2] : Ids[1]);
    if (Kind == Preset::NarrowWide) Result.root_.ratio_ = {.3, .7};
    if (Kind == Preset::OneAndTwo) Result.Split(Ids[1], Edge::Bottom, Ids[2]);
    if (Kind == Preset::Four) {
        Result.Split(Ids[0], Edge::Right, Ids[1]);
        Result.Split(Ids[2], Edge::Right, Ids[3]);
    }
    return Result;
}

std::optional<PanelLayout> PanelLayout::Decode(const QJsonObject& Saved, const QStringList& Ids) {
    QSet<QString> Left(Ids.begin(), Ids.end());
    PanelLayout Result;
    if (Ids.size() > MaxPanels || Left.size() != Ids.size() || Left.contains(QString{}) ||
        !readNode(Saved, Result.root_, Left, 0) || !Left.isEmpty()) return {};
    return Result;
}
QJsonObject PanelLayout::Encode() const { return encodeNode(root_); }
QStringList PanelLayout::Ids() const {
    QStringList Result;
    collect(root_, Result);
    return Result;
}
std::optional<PanelLayout::Preset> PanelLayout::Matches() const {
    const auto List = Ids();
    for (auto Kind : {Preset::One, Preset::SideBySide, Preset::NarrowWide, Preset::Stacked, Preset::OneAndTwo, Preset::Four})
        if (List.size() == PresetCount(Kind) && *this == Make(Kind, List)) return Kind;
    return {};
}

PanelLayout::Placement PanelLayout::Arrange(const QRect& Area, int HandleWidth, const MinimumOf& Minimum) const {
    Placement Result;
    const auto Size = MinimumSize(HandleWidth, Minimum);
    Result.fits_ = Area.width() >= Size.width() && Area.height() >= Size.height();
    QVector<int> Path;
    arrange(root_, Area, std::max(0, HandleWidth), Minimum, Path, Result);
    return Result;
}

QSize PanelLayout::MinimumSize(int HandleWidth, const MinimumOf& Minimum) const {
    return minimumSize(root_, std::max(0, HandleWidth), Minimum);
}

bool PanelLayout::Split(const QString& Id, Edge Where, const QString& New, int Most) {
    if (New.isEmpty() || Id.isEmpty() || Contains(New) || Count() >= Most) return false;
    return split(root_, Id, Where == Edge::Left || Where == Edge::Right ? Qt::Horizontal : Qt::Vertical,
                 Where == Edge::Left || Where == Edge::Top, New);
}
bool PanelLayout::Remove(const QString& Id) { return !Id.isEmpty() && removePanel(root_, Id); }
bool PanelLayout::Exchange(const QString& A, const QString& B) {
    if (!Contains(A) || !Contains(B)) return false;
    exchange(root_, A, B);
    return true;
}

bool PanelLayout::MoveHandle(const Handle& Which, int Position, const QRect& Area, int HandleWidth, const MinimumOf& Minimum) {
    auto* N = branch(root_, Which);
    if (!N) return false;
    const auto Placed = Arrange(Area, HandleWidth, Minimum);
    if (!Placed.fits_) return false;
    const int I = Which.index_;
    const auto& A = N->children_[I];
    const auto& B = N->children_[I + 1];
    const auto Box = bounds(A, Placed);
    const auto Axis = N->orientation_;
    const int Span = along(Box.size(), Axis) + along(bounds(B, Placed).size(), Axis);
    const int Low = std::max(1, along(minimumSize(A, HandleWidth, Minimum), Axis));
    const int High = Span - std::max(1, along(minimumSize(B, HandleWidth, Minimum), Axis));
    if (High < Low) return false;
    const int Size = std::clamp(Position - (Axis == Qt::Horizontal ? Box.x() : Box.y()), Low, High);
    if (Size == along(Box.size(), Axis)) return true;
    const double Pair = N->ratio_[I] + N->ratio_[I + 1];
    N->ratio_[I] = Pair * Size / Span;
    N->ratio_[I + 1] = Pair * (Span - Size) / Span;
    return true;
}
bool PanelLayout::EqualizeHandle(const Handle& Which) {
    auto* N = branch(root_, Which);
    if (!N) return false;
    const int I = Which.index_;
    N->ratio_[I] = N->ratio_[I + 1] = (N->ratio_[I] + N->ratio_[I + 1]) / 2;
    return true;
}
void PanelLayout::Equalize() {
    const auto Balance = [](auto&& Self, Node& N) -> void {
        if (N.children_.isEmpty()) return;
        N.ratio_.fill(1. / N.children_.size());
        for (auto& Child : N.children_) Self(Self, Child);
    };
    Balance(Balance, root_);
}
QString PanelLayout::Neighbor(const QString& Id, Edge Where, const QRect& Area, const QStringList& Prefer) const {
    return adjacent(*this, Id, Area, Where, Prefer);
}
QString PanelLayout::LongestBorder(const QString& Id, const QRect& Area) const {
    return adjacent(*this, Id, Area, {}, {});
}
QString PanelLayout::PlaceName(const QString& Id) const {
    const auto List = Ids();
    if (!List.contains(Id)) return {};
    if (List.size() == 1) return QCoreApplication::translate("PanelLayout", "패널");
    const QRect Area(0, 0, 10000, 10000);
    const auto Boxes = Arrange(Area, 0, [](const QString&) { return QSize(1, 1); }).panels_;
    const auto Name = [&](const QRect& Box) {
        const bool L = Box.left() == Area.left(), R = Box.right() == Area.right();
        const bool T = Box.top() == Area.top(), B = Box.bottom() == Area.bottom();
        if (L != R && T != B) {
            if (L) return T ? QCoreApplication::translate("PanelLayout", "왼쪽 위 패널")
                            : QCoreApplication::translate("PanelLayout", "왼쪽 아래 패널");
            return T ? QCoreApplication::translate("PanelLayout", "오른쪽 위 패널")
                     : QCoreApplication::translate("PanelLayout", "오른쪽 아래 패널");
        }
        if (L != R) return L ? QCoreApplication::translate("PanelLayout", "왼쪽 패널")
                             : QCoreApplication::translate("PanelLayout", "오른쪽 패널");
        if (T != B) return T ? QCoreApplication::translate("PanelLayout", "위 패널")
                             : QCoreApplication::translate("PanelLayout", "아래 패널");
        return QCoreApplication::translate("PanelLayout", "가운데 패널");
    };
    const auto Base = Name(Boxes.value(Id));
    int Count = 0, Number = 0;
    for (const auto& Key : List) {
        if (Name(Boxes.value(Key)) == Base) ++Count;
        if (Key == Id) Number = Count;
    }
    return Count > 1 ? QCoreApplication::translate("PanelLayout", "%1 %2").arg(Base).arg(Number) : Base;
}
}
