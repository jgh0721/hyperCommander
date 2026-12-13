// Sample pinned streams only. Bound reads and dictionary memory regardless
// of input size. A repeated 4-byte sequence predicts useful LZ matches.
Result<QString> SelectZipxMethod(UpdateItem& Item, const SevenZipCreateSettings& Settings,
    std::shared_ptr<State> Shared)
{
    if (Item.directory_ || Item.size_ < 128) return QString("Copy");
    if (Item.size_ < 4096) return QString("Deflate");
    Com<Input> Planned;
    Input* Stream = Item.input_.get();
    if (Item.planned_) {
        Planned.value_ = new Input(Shared);
        if (!Planned->BindPlannedSource(Item.path_, *Item.planned_, nullptr))
            return Failure("7zip-planned-input-changed", ErrorCategory::StaleRevision);
        Stream = Planned.value_;
    }
    if (!Stream) return Failure("zipx-profile-source");
    const auto Block = UInt32(std::min<uint64_t>(Item.size_ / 3, 32768));
    QByteArray Sample(Block, Qt::Uninitialized);
    std::vector<uint32_t> Seen(65536, 0);
    unsigned Hits = 0, Text = 0;
    for (uint64_t At : {uint64_t(0), (Item.size_ - Block) / 2, Item.size_ - Block}) {
        if (auto Stop = Shared->context_.Check({"7zip"})) return *Stop;
        UInt32 Done = 0;
        if (Stream->Seek(At, 0, nullptr) != S_OK || Stream->Read(Sample.data(), Block, &Done) != S_OK || Done != Block)
            return Failure("zipx-profile-read");
        for (UInt32 I = 0; I + 4 <= Block; ++I) {
            const auto Word = zipMetadata::U32(Sample, I);
            auto& Slot = Seen[(Word * 2654435761u) >> 16];
            Hits += Slot == Word;
            Slot = Word;
            const auto Byte = uchar(Sample[I]);
            Text += (Byte >= 32 && Byte < 127) || Byte == 10 || Byte == 13 || Byte == 9;
        }
    }
    if (Stream->Seek(0, 0, nullptr) != S_OK) return Failure("zipx-profile-rewind");
    const unsigned Count = (Block - 3) * 3;
    if (Hits * 100 < Count && Text * 10 < Count * 9) return QString("Copy");
    if (Item.size_ < 16384) return QString("Deflate");
    if (Settings.level_ >= 7 || (Settings.level_ >= 5 && Text * 10 > Count * 8 && Item.size_ >= 131072))
        return QString("XZ");
    return QString("ZipZstd");
}

// Each group uses a fresh ZIP stream. Never recompress, decrypt or recopy
// earlier groups. Move verification hashes back after the SDK releases inputs.
Result<Unit> WriteAdaptiveZipx(IOutArchive* Writer, std::vector<UpdateItem>& Items, const QString& Path,
    const SevenZipCreateSettings& Settings, uint64_t Limit, std::shared_ptr<State> Shared)
{
    std::map<QString, std::vector<UpdateItem>> Groups;
    for (auto& Item : Items) {
        auto Chosen = SelectZipxMethod(Item, Settings, Shared);
        if (!Chosen.HasValue()) return Chosen.Failure();
        Item.zipMethod_ = Chosen.Value();
        Groups[Chosen.Value()].push_back(std::move(Item));
    }
    Items.clear();
    QStringList Sources;
    const auto Cleanup = qScopeGuard([&] { for (const auto& Source : Sources) QFile::remove(Source); });
    uint64_t Remaining = Limit;
    for (auto& [Method, Group] : Groups) {
        Com<ISetProperties> Properties;
        if (Writer->QueryInterface(IID_ISetProperties, reinterpret_cast<void**>(&Properties.value_)) != S_OK)
            return Failure("zipx-method-properties");
        const wchar_t* Keys[]{L"x", L"cu", L"tc", L"ta", L"m", L"mt", L"em"};
        PROPVARIANT Values[7]{};
        Values[0].vt = VT_UI4; Values[0].ulVal = Settings.level_;
        for (int I = 1; I <= 3; ++I) { Values[I].vt = VT_BOOL; Values[I].boolVal = VARIANT_TRUE; }
        Values[4].vt = VT_BSTR; Values[4].bstrVal = SysAllocString(Method.toStdWString().c_str());
        Values[5].vt = VT_UI4; Values[5].ulVal = Settings.threads_.value_or(4);
        Values[6].vt = VT_BSTR; Values[6].bstrVal = SysAllocString(L"AES256");
        const auto Set = Properties->SetProperties(Keys, Values, Settings.encrypt_ ? 7 : 6);
        for (auto& Value : Values) PropVariantClear(&Value);
        if (Set != S_OK) return Failure("zipx-method-options");
        QFile Output(Path + QString(".group%1.zip").arg(Sources.size()));
        if (!Output.open(QIODevice::ReadWrite | QIODevice::NewOnly)) return Failure("zipx-method-open");
        Sources.push_back(Output.fileName());
        {
            Com<UpdateOutput> Stream{new UpdateOutput(&Output, Limit, Shared)};
            Com<UpdateCallback> Callback{new UpdateCallback(Group, Shared, Settings.encrypt_, true, nullptr)};
            const auto Code = Writer->UpdateItems(Stream.value_, UInt32(Group.size()), Callback.value_);
            if (Code != S_OK || Shared->error_) return Shared->Result(Code);
        }
        if (!Output.flush() || Output.size() < 22 || uint64_t(Output.size() - 22) > Remaining)
            return Failure("zipx-group-limit", ErrorCategory::BudgetExceeded);
        Remaining -= Output.size() - 22;
        Output.close();
        for (auto& Item : Group) Items.push_back(std::move(Item));
    }
    if (Sources.size() == 1) return QFile::rename(Sources.front(), Path) ? Result<Unit>(Unit{}) : Result<Unit>(Failure("zipx-method-publish"));
    auto Combined = zipx::Assemble(Sources, Path, 0, Limit, Shared->context_);
    if (!Combined.HasValue()) return Combined.Failure();
    return Unit{};
}
