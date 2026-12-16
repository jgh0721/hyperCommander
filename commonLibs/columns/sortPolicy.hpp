#pragma once
#include "fieldCondition.hpp"

namespace hc::columns
{
    inline FieldDefinition SortField(const ColumnDefinition& Column, const QVector<FieldDefinition>& Fields)
    {
        const auto Id = !Column.sortField_.isEmpty() ? Column.sortField_ : Column.template_.isEmpty() ? Column.fieldId_ : QString{};
        for (const auto& Field : Fields) if (Field.id_ == Id) return Field;
        return {};
    }
    inline Qt::SortOrder InitialOrder(const ColumnDefinition& Column, const FieldDefinition& Field)
    {
        return Column.firstOrder_ == FirstOrder::Descending || (Column.firstOrder_ == FirstOrder::Field && Field.descending_)
            ? Qt::DescendingOrder : Qt::AscendingOrder;
    }
    inline CellValue PendingValue(FieldType Type, const std::optional<QString>& Text = {})
    {
        switch (Type) {
        case FieldType::Text: return CellValue::Ready(Text.value_or(QString{}));
        case FieldType::Integer: case FieldType::UnsignedInteger: case FieldType::Real:
            if (const auto Number = FieldNumber::Parse(Text.value_or("0"), Type)) {
                if (Type == FieldType::Integer) return CellValue::Ready(Number->signed_);
                if (Type == FieldType::UnsignedInteger) return CellValue::Ready(Number->unsigned_);
                return CellValue::Ready(Number->real_);
            }
            break;
        case FieldType::Boolean:
            if (!Text || *Text == "false" || *Text == "0") return CellValue::Ready(false);
            if (*Text == "true" || *Text == "1") return CellValue::Ready(true);
            break;
        case FieldType::Date:
            if (!Text) return CellValue::Ready(QDate(1, 1, 1));
            if (const auto Date = QDate::fromString(*Text, Qt::ISODate); Date.isValid()) return CellValue::Ready(Date);
            break;
        case FieldType::Time:
            if (!Text) return CellValue::Ready(QTime(0, 0));
            if (const auto Time = QTime::fromString(*Text, Qt::ISODate); Time.isValid()) return CellValue::Ready(Time);
            break;
        case FieldType::Timestamp:
            if (!Text) return CellValue::Ready(QDateTime(QDate(1, 1, 1), QTime(0, 0)));
            if (const auto Date = QDateTime::fromString(*Text, Qt::ISODate); Date.isValid()) return CellValue::Ready(Date);
            break;
        }
        return CellValue::Missing(ValueState::Error, "pending-value");
    }
}
