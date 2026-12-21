#pragma once
#include <QtCore/private/qzipwriter_p.h>

namespace hc::test
{
    inline void MakeOfficeWorkbook(const QString& Path)
    {
        QZipWriter Zip(Path);
        QByteArray Types = R"(<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>)";
        Zip.addFile("_rels/.rels",QByteArray(R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>)"));
        QByteArray Workbook = R"(<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets>)";
        QByteArray Links = R"(<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)";
        for (int I = 1; I <= 3; ++I) {
            Types += QString(R"(<Override PartName="/xl/worksheets/sheet%1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>)").arg(I).toUtf8();
            Workbook += QString(R"(<sheet name="%1분기" sheetId="%1" r:id="rId%1"/>)").arg(I).toUtf8();
            Links += QString(R"(<Relationship Id="rId%1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet%1.xml"/>)").arg(I).toUtf8();
            QByteArray Sheet = R"(<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><cols><col min="1" max="4" width="7.3" customWidth="1"/></cols><sheetData>)";
            int Row = 0;
            for (auto Line : {"구분,1월,2월,3월","매출,1240,1310,1402","비용,880,905,931","이익,360,405,471",",,,","합계,3952,,"}) {
                Sheet += QString(R"(<row r="%1">)").arg(++Row).toUtf8();
                int Col = 0;
                for (const auto& Item : QString(Line).split(',')) {
                    const QString Ref = QChar('A'+Col++)+QString::number(Row);
                    if (!Item.isEmpty()) Sheet += QString(R"(<c r="%1" t="inlineStr"><is><t>%2</t></is></c>)").arg(Ref,Item).toUtf8();
                }
                Sheet += "</row>";
            }
            Zip.addFile(QString("xl/worksheets/sheet%1.xml").arg(I),Sheet+"</sheetData></worksheet>");
        }
        Zip.addFile("[Content_Types].xml",Types+"</Types>");
        Zip.addFile("xl/workbook.xml",Workbook+"</sheets></workbook>");
        Zip.addFile("xl/_rels/workbook.xml.rels",Links+"</Relationships>");
        Zip.close();
    }
}
