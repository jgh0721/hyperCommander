#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
#include <QtitanGrid.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QKeyEvent>
#include <QMouseEvent>

namespace hc::ui
{
    // File-manager mode keeps the cursor independent of marks. All positions
    // here are display rows. The thumbnail view maps them back to grid rows.
    class FileRowSelection
    {
    public:
        explicit FileRowSelection(Qtitan::GridViewBase* View) : view_(View) {}

        static bool NavigationKey(QKeyCombination Key)
        {
            const auto Modifiers = Key.keyboardModifiers() & ~Qt::KeypadModifier;
            if (Modifiers == (Qt::ShiftModifier | Qt::ControlModifier))
                return Key.key() == Qt::Key_Home || Key.key() == Qt::Key_End;
            if (Modifiers != Qt::ShiftModifier) return false;
            switch (Key.key()) {
            case Qt::Key_Up: case Qt::Key_Down: case Qt::Key_Left: case Qt::Key_Right:
            case Qt::Key_Home: case Qt::Key_End: case Qt::Key_PageUp: case Qt::Key_PageDown: return true;
            default: return false;
            }
        }

        void Click(const QMouseEvent& Mouse, const Qtitan::GridHitInfo& Hit, auto SelectRange) const
        {
            if (Mouse.type() != QEvent::MouseButtonPress || Mouse.button() != Qt::LeftButton
                || Hit.info() != Qtitan::GridHitInfo::Cell || !Hit.row().isValid()) return;
            // Read the anchor before Qtitan moves the cursor to the clicked row.
            const int Row = Hit.row().rowIndex();
            if (Mouse.modifiers() == Qt::ControlModifier) SelectRange(Row, Row, Qtitan::Invert);
            else if (Mouse.modifiers() == Qt::ShiftModifier) {
                const int Focus = view_->focusedRowIndex();
                SelectRange(Focus >= 0 ? Focus : Row, Row, Qtitan::Select);
            }
        }

        void ToggleAndAdvance(const Qtitan::GridRow& Row, bool Selectable, bool Advance, auto Marked) const
        {
            if (Selectable && Row.isValid() && Row.type() == Qtitan::GridRow::DataRow) {
                view_->selectRow(Row.rowIndex(), Qtitan::Invert);
                Marked(view_->modelController()->isRowSelected(Row));
            }
            if (Advance) view_->navigateDown(Qt::ControlModifier);
        }

        void InvertAlongNavigation(QKeyCombination Key, auto SelectRange) const
        {
            const int Before = view_->focusedRowIndex();
            if (Before < 0) return;
            switch (Key.key()) {
            case Qt::Key_Up: view_->navigateUp(Qt::ControlModifier); break;
            case Qt::Key_Down: view_->navigateDown(Qt::ControlModifier); break;
            case Qt::Key_Left: view_->navigateLeft(Qt::ControlModifier); break;
            case Qt::Key_Right: view_->navigateRight(Qt::ControlModifier); break;
            case Qt::Key_Home: view_->setFocusedRowIndex(0, Qt::ControlModifier); break;
            case Qt::Key_End: view_->setFocusedRowIndex(view_->getRowCount() - 1, Qt::ControlModifier); break;
            case Qt::Key_PageUp: view_->navigatePageUp(Qt::ControlModifier); break;
            case Qt::Key_PageDown: view_->navigatePageDown(Qt::ControlModifier); break;
            default: return;
            }
            InvertMovedRows(Key, Before, view_->focusedRowIndex(), view_->getRowCount(), SelectRange);
        }

        static void InvertMovedRows(QKeyCombination Key, int Before, int After, int RowCount, auto SelectRange)
        {
            if (After < 0 || Before == After) return;
            // Between pages leave the landing row for the next move, except
            // at a boundary where there is no next row to move to.
            const int Step = After > Before ? 1 : -1;
            const bool IncludeDestination = (Key.keyboardModifiers() & ~Qt::KeypadModifier) == Qt::ShiftModifier
                && (Key.key() == Qt::Key_Home || Key.key() == Qt::Key_End
                    || (Key.key() == Qt::Key_PageUp && After == 0)
                    || (Key.key() == Qt::Key_PageDown && After == RowCount - 1));
            SelectRange(Before, IncludeDestination ? After : After - Step, Qtitan::Invert);
        }

        void SelectRange(int First, int Last, Qtitan::SelectionOperation Operation, auto Selectable, auto RowAt) const
        {
            const int Step = Last >= First ? 1 : -1;
            const int Stop = Last + Step;
            const auto* FirstColumn = view_->getFirstColumn();
            const auto* LastColumn = view_->getLastColumn();
            int RangeStart = -1, RangeEnd = -1;
            const auto Flush = [&] {
                if (RangeStart < 0) return;
                view_->selectRange(qMin(RangeStart, RangeEnd), qMax(RangeStart, RangeEnd),
                    FirstColumn ? FirstColumn->index() : -1, LastColumn ? LastColumn->index() : -1, Operation);
                RangeStart = RangeEnd = -1;
            };
            view_->beginUpdate();
            for (int I = First; I != Stop; I += Step) {
                const auto Row = RowAt(I);
                if (!Row.isValid() || Row.type() != Qtitan::GridRow::DataRow || !Selectable(Row.modelIndex(0))) {
                    Flush();
                    continue;
                }
                if (RangeStart >= 0 && Row.rowIndex() != RangeEnd + Step) Flush();
                if (RangeStart < 0) RangeStart = Row.rowIndex();
                RangeEnd = Row.rowIndex();
            }
            Flush();
            view_->endUpdate();
        }

    private:
        Qtitan::GridViewBase* view_;
    };
}
