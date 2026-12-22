#pragma once
#include <array>
#include <string_view>
namespace hc::document {
template<class String>
inline bool IsOfficeDocumentFormat(const String& Format)
{
    return Format == "docx" || Format == "xlsx" || Format == "pptx";
}
template<class String>
inline bool IsWebDocumentFormat(const String& Format)
{
    return Format == "hwp" || Format == "hwpx" || IsOfficeDocumentFormat(Format);
}
// These readers present their own final text widget or rendered Markdown.
template<class String>
inline bool IsPlainTextOrMarkdown(const String& Format)
{
    return Format == "txt" || Format == "text" || Format == "md" || Format == "markdown";
}
inline constexpr auto ImageDocumentExtensions = std::to_array<std::string_view>({
    "png", "jpg", "jpeg", "jpe", "jfif", "bmp", "gif", "tif", "tiff", "webp", "ico", "svg", "svgz", "cur", "icns", "tga", "wbmp",
    "pbm", "pgm", "ppm", "xbm", "xpm", "heic", "heif", "avif", "jp2", "j2k", "jpf", "jxl", "qoi", "dds", "pcx", "psd", "psb"
});
inline constexpr auto ImageBookExtensions = std::to_array<std::string_view>({
    "cbz", "cbr", "cb7", "zip", "zipx", "rar", "7z", "001", "cab", "msi", "iso", "alz", "egg", "exe"
});
inline constexpr auto DocumentExtensions = [] {
    constexpr auto Other = std::to_array<std::string_view>({
        "txt", "text", "smi", "srt", "rst", "md", "markdown", "log", "json", "cpp", "hpp", "h", "c", "cc", "cxx", "hxx", "cmake",
        "xml", "py", "js", "ts", "sql", "ini", "cfg", "conf", "csv", "tsv", "yaml", "yml", "html", "htm", "css", "ps1",
        "go", "rs", "java", "cs", "qss", "qml", "ui", "bat", "cmd", "sh", "toml", "pdf", "hwp", "hwpx", "docx", "xlsx", "pptx", "epub",
        "png", "jpg", "jpeg", "jpe", "jfif", "bmp", "gif", "tif", "tiff", "webp", "ico", "svg", "svgz", "cur", "icns", "tga", "wbmp",
        "pbm", "pgm", "ppm", "xbm", "xpm", "heic", "heif", "avif", "jp2", "j2k", "jpf", "jxl", "qoi", "dds", "pcx", "psd", "psb",
        "db", "sqlite", "sqlite3", "db3", "s3db", "sl3"
    });
    std::array<std::string_view, Other.size() + ImageBookExtensions.size()> Extensions{};
    std::size_t Size = 0;
    for (const auto Extension : Other) Extensions[Size++] = Extension;
    for (const auto Extension : ImageBookExtensions) Extensions[Size++] = Extension;
    return Extensions;
}();
// SQLite 데이터베이스(HyperEditor · HyperViewer 의 SQLite 작업 창). 확장자가 없는 파일은 머리 16바이트로 알아본다.
inline constexpr auto SqliteDocumentExtensions = std::to_array<std::string_view>({"db", "sqlite", "sqlite3", "db3", "s3db", "sl3"});
inline bool DocumentImageFormatMatches(std::string_view Format, std::string_view Extension)
{
    // XBM/XPM are C source too. Qt's XBM reader accepts any two numeric
    // #defines as dimensions, so known text/source suffixes take precedence
    // over these ambiguous codecs. Binary image signatures still win.
    if (Format != "xbm" && Format != "xpm") return true;
    for (const auto Image : ImageDocumentExtensions) if (Image == Extension) return true;
    for (const auto Document : DocumentExtensions) if (Document == Extension) return false;
    return true;
}
}
