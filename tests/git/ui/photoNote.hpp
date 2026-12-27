#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>

/// 시안과 같은 자료의 저장소와, 이력을 빠르게 만드는 도구. 커밋마다 git을 띄우지 않고 git fast-import 한 번으로 만든다.
namespace hc::test
{
    struct FileChange
    {
        QByteArray          path_;
        QByteArray          bytes_;
        bool                remove_ = false;
        QByteArray          from_;                  // 비어 있지 않으면 이 경로에서 이름을 바꾼 뒤 bytes_ 를 쓴다
    };

    class Importer
    {
    public:
        /// 커밋 하나를 더하고 표식을 돌려준다. Parents 가 비면 새 뿌리다.
        int                 Commit( const QByteArray& Ref, const QString& Subject, const QString& Author, const QDateTime& When, const QList<int>& Parents, const QList<FileChange>& Files = {} );
        void                Reset( const QByteArray& Ref, int Mark );
        void                Tag( const QByteArray& Name, int Mark, const QDateTime& When );     // 주석 태그
        /// 저장소를 만들고 넣는다. 표식마다 커밋 번호를 돌려준다.
        QHash<int, QByteArray> Write( const QString& Repository, const QByteArray& Head = "refs/heads/main" );
    private:
        QByteArray          stream_;
        int                 next_ = 0;
    };

    struct PhotoNote
    {
        QString             path_;
        QHash<QString, QByteArray> ids_;            // 시안의 번호 → 실제 번호
        QByteArray operator[]( const QString& Board ) const { return ids_.value( Board ); }
    };
    [[nodiscard]] PhotoNote MakePhotoNote( const QString& Folder );
    [[nodiscard]] QDateTime At( const char* Text );     // 2026-12-26 09:32 ( 이 PC의 시간대 )
}
