#pragma once

/// 모듈
#include "core/resultCache.hpp"
#include "core/querySyntax.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractTableModel>
#include <QCache>
#include <QIcon>

namespace hc::search
{
    class SnippetRequests;
    QIcon ShellIcon(QString Ext, bool Folder, int Pixels);
    QString ResultSize(quint64 Bytes);

    // 행은 캐시에 한 번만 보관한다. 삽입 통지 전에는 직전 페이지까지만 노출한다.
    class ResultModel final : public QAbstractTableModel
    {
    public:
        // Pc는 여러 PC를 찾을 때만 이름 바로 뒤에 보인다. 저장한 열 번호를 바꾸지 않으려고 끝에 둔다.
        enum Column { Name, Path, Size, Modified, Attributes, Pc, Columns };
        ResultModel(const ResultCache& Cache, QObject* Parent);
        int rowCount(const QModelIndex& Parent = {}) const override { return Parent.isValid() ? 0 : count_; }
        int columnCount(const QModelIndex& Parent = {}) const override { return Parent.isValid() ? 0 : Columns; }
        QVariant data(const QModelIndex& Cell, int Role = Qt::DisplayRole) const override;
        QVariant headerData(int Section, Qt::Orientation Direction, int Role) const override;
        void Sync(const Query& Input);
        void SetSteps(const QStringList& Steps)
        {
            steps_.clear();
            for (const auto& Text : Steps) steps_.append(ParseQuery(Text));
        }
        QList<Range> Matches(const QString& Text, bool Folder) const;
        static QString Caption(int Column);
        QString Heading(int Column, bool Two = false) const;
        bool Content() const { return query_.content_; }
        index::SnippetRow Snippet(int Row) const;
        // 목록이 읽는 캐시를 바꾼다. 내 PC만 찾을 때와 여러 PC를 찾을 때의 캐시가 다르다.
        void SetCache(const ResultCache& Cache);
        quint32 Source(int Row) const { return Row >= 0 && Row < cache_->Rows().size() ? cache_->Rows()[Row].source_ : 0; }
        QHash<quint32,SnippetRequests*> snippets_;
        QHash<quint32,QString> names_;
        std::function<QIcon(QString,bool,int)> icon_;
    private:
        const ResultCache* cache_;
        bool replaced_ = false;
        int count_ = 0;
        quint64 view_ = 0;
        Query query_;
        QList<Query> steps_;
        mutable QCache<QString,QIcon> icons_{128};
    };
}
