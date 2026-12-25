// Optional WFX 2.1 calls. No handles or pointers cross the process boundary.
template <class F> Result<QJsonObject> WithEncoding(HMODULE Module, const char *Wide, F Call)
{
    if (auto Fn = GetProcAddress(Module, Wide))
        return Call.template operator()<wchar_t>(Fn);
    if (auto Fn = GetProcAddress(Module, QByteArray(Wide).chopped(1).constData()))
        return Call.template operator()<char>(Fn);
    return Unsupported("host-wfx-unsupported");
}
void Status(HMODULE Module, QString Directory, int Phase, int Operation)
{
    if (!Operation)
        return;
    if (auto Fn = Export<void(__stdcall *)(wchar_t *, int, int)>(Module, "FsStatusInfoW"))
    {
        auto Dir = Buffer(Directory);
        Fn(Dir.data(), Phase, Operation);
    }
    else if (auto FnA = Export<void(__stdcall *)(char *, int, int)>(Module, "FsStatusInfo"))
    {
        char Dir[MAX_PATH]{};
        if (WriteText(Dir, MAX_PATH, Directory))
            FnA(Dir, Phase, Operation);
    }
}
Result<QJsonObject> Execute(HMODULE Module, const QString &Remote, const QString &Verb)
{
    const bool Chmod = Verb.startsWith("chmod ") && (Verb.size() == 9 || Verb.size() == 10) &&
                       std::all_of(Verb.begin() + 6, Verb.end(), [](QChar Ch) { return Ch >= '0' && Ch <= '7'; });
    if (Verb != "open" && Verb != "properties" && !Chmod && !(Verb.startsWith("quote ") && Verb.size() > 6))
        return Invalid("host-wfx-verb");
    return WithEncoding(Module, "FsExecuteFileW", [&]<class C>(FARPROC Fn) -> Result<QJsonObject> {
        C PathName[1024]{}, Command[1024]{};
        if (!WriteText(PathName, sizeof(C) == 1 ? MAX_PATH : 1024, Remote) || !WriteText(Command, 1024, Verb))
            return Invalid("host-wfx-command");
        const int Code = reinterpret_cast<int(__stdcall *)(HWND, C *, C *)>(Fn)(nullptr, PathName, Command);
        if (Code == 1)
            return HostError("host-wfx-execute-failed");
        if (Code < -2 || Code > 0)
            return Invalid("host-wfx-execute-result");
        QJsonObject Result{{"code", Code}};
        if (Code == -2)
        {
            auto Target = ReadText(PathName, MAX_PATH);
            if (!Target || (!Path(*Target, true) && !Path(*Target, false)))
                return Invalid("host-wfx-link");
            Result["target"] = *Target;
        }
        return Result;
    });
}
// Keep the base64 frame below 1 MiB, even with JSON framing.
constexpr int MaxPixels = 384;
Result<QJsonObject> Pixels(QImage Picture, bool Cache)
{
    if (Picture.isNull() || Picture.width() > MaxPixels || Picture.height() > MaxPixels)
        return Invalid("host-wfx-image");
    Picture = Picture.convertToFormat(QImage::Format_RGBA8888);
    if (Picture.isNull())
        return Invalid("host-wfx-pixels");
    const auto Raw = QByteArray::fromRawData(reinterpret_cast<const char *>(Picture.constBits()), Picture.sizeInBytes());
    return QJsonObject{{"width", Picture.width()},
                       {"height", Picture.height()},
                       {"cache", Cache},
                       {"rgba", QString::fromLatin1(Raw.toBase64())}};
}
bool Fits(HBITMAP Image, int Width, int Height)
{
    BITMAP Info{};
    return Image && GetObjectW(Image, sizeof(Info), &Info) == sizeof(Info) && Info.bmWidth > 0 && Info.bmHeight > 0 &&
           Info.bmWidth <= Width && Info.bmHeight <= Height;
}
Result<QJsonObject> Icon(HMODULE Module, const QString &Remote, int Flags)
{
    return WithEncoding(Module, "FsExtractCustomIconW", [&]<class C>(FARPROC Fn) -> Result<QJsonObject> {
        C Name[1024]{};
        if (!WriteText(Name, sizeof(C) == 1 ? MAX_PATH : 1024, Remote))
            return Invalid("host-wfx-icon-name");
        HICON Handle = nullptr;
        const int Result = reinterpret_cast<int(__stdcall *)(C *, int, HICON *)>(Fn)(Name, Flags, &Handle);
        if (!Result)
            return Unsupported("host-wfx-default-icon");
        if (Result == 3 && !(Flags & 2))
            return QJsonObject{{"delayed", true}};
        if (Result != 1 && Result != 2)
            return Invalid("host-wfx-icon-result");
        auto Destroy = qScopeGuard([&] {
            if (Result == 2 && Handle)
                DestroyIcon(Handle);
        });
        ICONINFO Info{};
        if (!Handle || !GetIconInfo(Handle, &Info))
            return Invalid("host-wfx-icon-handle");
        auto Release = qScopeGuard([&] {
            if (Info.hbmColor)
                DeleteObject(Info.hbmColor);
            if (Info.hbmMask)
                DeleteObject(Info.hbmMask);
        });
        if (!Fits(Info.hbmColor ? Info.hbmColor : Info.hbmMask, MaxPixels, MaxPixels))
            return Invalid("host-wfx-icon-size");
        return Pixels(QImage::fromHICON(Handle), false);
    });
}
Result<QJsonObject> Preview(HMODULE Module, const QString &Remote, int Width, int Height, const QString &Scratch)
{
    return WithEncoding(Module, "FsGetPreviewBitmapW", [&]<class C>(FARPROC Fn) -> Result<QJsonObject> {
        C Name[1024]{};
        if (!WriteText(Name, sizeof(C) == 1 ? MAX_PATH : 1024, Remote))
            return Invalid("host-wfx-preview-name");
        HBITMAP Handle = nullptr;
        const int Code = reinterpret_cast<int(__stdcall *)(C *, int, int, HBITMAP *)>(Fn)(Name, Width, Height, &Handle);
        auto Release = qScopeGuard([&] {
            if (Handle)
                DeleteObject(Handle);
        });
        const bool Cache = Code & 256;
        switch (Code & ~256)
        {
        case 0:
            return Unsupported("host-wfx-no-preview");
        case 1:
            if (!Fits(Handle, Width, Height))
                return Invalid("host-wfx-preview-size");
            return Pixels(QImage::fromHBITMAP(Handle), Cache);
        case 2:
        case 3: {
            auto File = ReadText(Name, MAX_PATH);
            if (!File || File->size() < 3 || !Path(*File, false) || File->at(1) != ':' || File->mid(2).contains(':'))
                return Invalid("host-wfx-preview-path");
            const QFileInfo Info(*File);
            const bool Temporary = (Code & ~256) == 3;
            if (!Info.isFile() || Info.isSymLink() ||
                (Temporary && (Scratch.isEmpty() || Info.canonicalPath() != QFileInfo(Scratch).canonicalFilePath())))
                return Invalid("host-wfx-preview-location");
            auto Cleanup = qScopeGuard([&] {
                if (Temporary)
                    QFile::remove(*File);
            });
            QImageReader Reader(*File);
            const auto Size = Reader.size();
            if (!Size.isValid() || Size.width() > 8192 || Size.height() > 8192 || Size.width() * Size.height() > 16777216)
                return Invalid("host-wfx-preview-source");
            if (Size.width() > Width || Size.height() > Height)
                Reader.setScaledSize(Size.scaled(Width, Height, Qt::KeepAspectRatio));
            return Pixels(Reader.read(), Cache);
        }
        default:
            return Invalid("host-wfx-preview-result");
        }
    });
}
Result<QJsonObject> Query(HMODULE Module, const QJsonObject &Request, const QString &Scratch)
{
    const auto Action = Request["action"].toString();
    if (Action == "root" && Request.size() == 1)
    {
        auto Fn = Export<void(__stdcall *)(char *, int)>(Module, "FsGetDefRootName");
        if (!Fn)
            return Unsupported("host-wfx-root");
        char Name[MAX_PATH]{};
        Fn(Name, MAX_PATH);
        const auto Root = ReadText(Name, MAX_PATH);
        if (!Root || Root->isEmpty())
            return Invalid("host-wfx-root-name");
        return QJsonObject{{"name", *Root}};
    }
    if (Action == "links" && Request.size() == 1)
    {
        auto Fn = Export<BOOL(__stdcall *)()>(Module, "FsLinksToLocalFiles");
        if (!Fn)
            return Unsupported("host-wfx-links");
        const auto Code = Fn();
        return QJsonObject{{"local", bool(Code)}};
    }
    if (Action == "view" && Request.size() == 1)
    {
        return WithEncoding(Module, "FsContentGetDefaultViewW", [&]<class C>(FARPROC Fn) -> Result<QJsonObject> {
            constexpr int Limit = 4096;
            C Body[Limit]{}, Headers[Limit]{}, Widths[Limit]{}, Options[Limit]{};
            if (reinterpret_cast<BOOL(__stdcall *)(C *, C *, C *, C *, int)>(Fn)(Body, Headers, Widths, Options, Limit) == FALSE)
                return HostError("host-wfx-view-failed");
            QJsonObject Out;
            for (auto Pair : std::initializer_list<std::pair<QString, C *>>{
                     {"body", Body}, {"headers", Headers}, {"widths", Widths}, {"options", Options}})
            {
                auto Value = ReadText(Pair.second, Limit);
                if (!Value)
                    return Invalid("host-wfx-view-length");
                Out[Pair.first] = *Value;
            }
            return Out;
        });
    }
    const auto Remote = Request["path"].toString();
    if (!Path(Remote, true))
        return Invalid("host-wfx-path");
    if (Action == "icon" && Request.size() == 3 && Integer(Request["flags"], 0, 3))
        return Icon(Module, Remote, Request["flags"].toInt());
    if (Action == "preview" && Request.size() == 4 && Integer(Request["width"], 1, MaxPixels) &&
        Integer(Request["height"], 1, MaxPixels))
        return Preview(Module, Remote, Request["width"].toInt(), Request["height"].toInt(), Scratch);
    if (Request.size() != 2)
        return Invalid("host-wfx-query");
    const char *Wide = Action == "stop"         ? "FsContentStopGetValueW"
                       : Action == "disconnect" ? "FsDisconnectW"
                       : Action == "local"      ? "FsGetLocalNameW"
                                                : nullptr;
    if (!Wide)
        return Invalid("host-wfx-action");
    return WithEncoding(Module, Wide, [&]<class C>(FARPROC Fn) -> Result<QJsonObject> {
        constexpr int Limit = sizeof(C) == 1 ? MAX_PATH : 1024;
        C Name[Limit]{};
        if (!WriteText(Name, Limit, Remote))
            return Invalid("host-wfx-path-encoding");
        if (Action == "stop")
            reinterpret_cast<void(__stdcall *)(C *)>(Fn)(Name);
        else if (Action == "disconnect")
        {
            if (reinterpret_cast<BOOL(__stdcall *)(C *)>(Fn)(Name) == FALSE)
                return HostError("host-wfx-disconnect-failed");
        }
        else
        {
            if (reinterpret_cast<BOOL(__stdcall *)(C *, int)>(Fn)(Name, Limit) == FALSE)
                return HostError("host-wfx-local-failed");
            auto Local = ReadText(Name, Limit);
            if (!Local || !Path(*Local, false))
                return Invalid("host-wfx-local-name");
            return QJsonObject{{"path", *Local}};
        }
        return QJsonObject{};
    });
}

bool PackField(int Type, const QJsonValue &Value, void *Out, int Limit)
{
    bool Ok = false;
    const auto Text = Value.toString();
    switch (Type)
    {
    case 1:
    case 6: {
        int Number = Type == 1 ? Text.toInt(&Ok) : Value.toBool();
        std::memcpy(Out, &Number, sizeof Number);
        return Type == 1 ? Ok : Value.isBool();
    }
    case 2:
    case 10: {
        auto Number = Text.toLongLong(&Ok);
        std::memcpy(Out, &Number, sizeof Number);
        return Ok && (Type != 10 || Number >= 0);
    }
    case 3: {
        double Number = Value.toDouble();
        std::memcpy(Out, &Number, sizeof Number);
        return Value.isDouble() && std::isfinite(Number);
    }
    case 4:
    case 5: {
        auto Date = QDate::fromString(Text, Qt::ISODate);
        auto Time = QTime::fromString(Text, Qt::ISODate);
        if (Type == 4 ? !Date.isValid() : !Time.isValid())
            return false;
        const WORD Parts[]{WORD(Type == 4 ? Date.year() : Time.hour()), WORD(Type == 4 ? Date.month() : Time.minute()),
                           WORD(Type == 4 ? Date.day() : Time.second())};
        std::memcpy(Out, Parts, sizeof Parts);
        return true;
    }
    case 7:
    case 8:
        return Value.isString() && WriteText(static_cast<char *>(Out), Limit, Text);
    case 11:
        return Value.isString() && WriteText(static_cast<wchar_t *>(Out), Limit / 2, Text);
    default:
        return false;
    }
}
Result<QJsonObject> SetField(HMODULE Module, const QJsonObject &Request)
{
    const bool End = Request["action"] == "flush";
    const int Type = Request["type"].toInt();
    alignas(16) std::array<std::byte, 65536> Bytes{};
    if (End ? Request.size() != 1
            : (Request.size() != 7 || !Integer(Request["field"], 0, 255) || !Integer(Request["unit"], 0, INT_MAX) ||
               !Integer(Request["flags"], 0, 7) || !PackField(Type, Request["value"], Bytes.data(), int(Bytes.size()))))
        return Invalid("host-wfx-set-field");
    return WithEncoding(Module, "FsContentSetValueW", [&]<class C>(FARPROC Fn) -> Result<QJsonObject> {
        C Name[1024]{};
        if (!End && !WriteText(Name, sizeof(C) == 1 ? MAX_PATH : 1024, Request["path"].toString()))
            return Invalid("host-wfx-set-path");
        if (sizeof(C) == 1 && Type == 11)
            return Unsupported("host-wfx-set-wide");
        const int Code = reinterpret_cast<int(__stdcall *)(C *, int, int, int, void *, int)>(Fn)(
            End ? nullptr : Name, End ? -1 : Request["field"].toInt(), Request["unit"].toInt(), Type,
            End ? nullptr : Bytes.data(), Request["flags"].toInt());
        if (Code == -1)
            return Unsupported("host-wfx-set-unsupported");
        if (Code == -2)
            return HostError("host-wfx-set-failed");
        if (Code)
            return Invalid("host-wfx-set-result");
        return QJsonObject{};
    });
}
