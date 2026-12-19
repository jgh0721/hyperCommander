#include "stdafx.h"
#include "mediaDialog.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include "inputRevision.hpp"

/// 플랫폼/프레임워크 헤더파일
#include "UniqueLibs/qtDialogFrame.hpp"
#include <fmstyle/StylePaint.h>
#include <QtWidgets>
#include <QtConcurrent>
#include <QImageReader>
#include <QImageWriter>

namespace hc::media
{
namespace
{
QString Id(QComboBox *Box)
{
    return Box->currentData().toString();
}
QTableWidgetItem *Cell(const QString &Text, bool Editable = false)
{
    auto *Item = new QTableWidgetItem(Text);
    if (!Editable)
        Item->setFlags(Item->flags() & ~Qt::ItemIsEditable);
    return Item;
}
bool IsImage(const QString &Path)
{
    return QImageReader::supportedImageFormats().contains(QFileInfo(Path).suffix().toLower().toLatin1());
}
bool IsCue(const QString &Path)
{
    return QFileInfo(Path).suffix().compare("cue", Qt::CaseInsensitive) == 0;
}
int InputTab(const Input &In)
{
    if (IsImage(In.path_))
        return 2;
    return std::any_of(In.streams_.begin(), In.streams_.end(), [](const Stream &S) { return S.type_ == "video"; }) ? 0 : 1;
}
void SelectData(QComboBox *Box, const QVariant &Value)
{
    const auto Index = Box->findData(Value);
    if (Index >= 0)
        Box->setCurrentIndex(Index);
}
} // namespace
MediaDialog::MediaDialog(const QStringList &Paths, QWidget *Parent) : QDialog(Parent)
{
    setObjectName("hc.media.convert");
    setWindowTitle(tr("포맷 변환기"));
    resize(860, 520);
    auto *Layout = new QVBoxLayout(this);
    tabs_ = new QTabBar;
    tabs_->addTab(tr("동영상 변환"));
    tabs_->addTab(tr("오디오 변환"));
    tabs_->addTab(tr("이미지 변환"));
    Layout->addWidget(tabs_);
    auto *Top = new QHBoxLayout;
    Layout->addLayout(Top);
    Top->addWidget(new QLabel(tr("작업")));
    action_ = new QComboBox;
    Top->addWidget(action_);
    Top->addStretch();
    auto *Sources = new QHBoxLayout;
    Layout->addLayout(Sources);
    sourceLabel_ = new QLabel(tr("입력"));
    Sources->addWidget(sourceLabel_);
    source_ = new QComboBox;
    source_->setObjectName("hc.media.inputs");
    source_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    Sources->addWidget(source_, 1);
    auto *Open = new QPushButton(tr("파일 추가…"));
    Sources->addWidget(Open);
    auto *Remove = new QPushButton(tr("제거"));
    Sources->addWidget(Remove);
    linkedName_ = new QLabel;
    Sources->addWidget(linkedName_);
    linked_ = new QPushButton(tr("연결 음원…"));
    Sources->addWidget(linked_);
    auto *Header = new QHBoxLayout;
    Layout->addLayout(Header);
    heading_ = new QLabel;
    Header->addWidget(heading_);
    Header->addStretch();
    Header->addWidget(new QLabel(tr("출력 형식")));
    format_ = new QComboBox;
    format_->setObjectName("hc.media.format");
    Header->addWidget(format_);
    codecLabel_ = new QLabel(tr("코덱"));
    Header->addWidget(codecLabel_);
    codec_ = new QComboBox;
    Header->addWidget(codec_);
    encoderLabel_ = new QLabel(tr("인코더"));
    Header->addWidget(encoderLabel_);
    encoder_ = new QComboBox;
    Header->addWidget(encoder_);
    tracks_ = new QTableWidget;
    tracks_->verticalHeader()->hide();
    tracks_->setSelectionBehavior(QAbstractItemView::SelectRows);
    tracks_->setAlternatingRowColors(true);
    Layout->addWidget(tracks_, 1);
    auto *Options = new QHBoxLayout;
    Layout->addLayout(Options);
    attach_ = new QPushButton(tr("오디오·자막 추가…"));
    Options->addWidget(attach_);
    rate_ = new QComboBox;
    rate_->addItem(tr("샘플레이트 유지"), 0);
    for (int Rate : {22050, 32000, 44100, 48000, 88200, 96000, 192000})
        rate_->addItem(QString::number(Rate) + " Hz", Rate);
    Options->addWidget(rate_);
    channels_ = new QComboBox;
    channels_->addItem(tr("채널 유지"), 0);
    channels_->addItem(tr("모노"), 1);
    channels_->addItem(tr("스테레오"), 2);
    Options->addWidget(channels_);
    bitrate_ = new QSpinBox;
    bitrate_->setRange(0, 1536);
    bitrate_->setSpecialValueText(tr("비트레이트 자동"));
    bitrate_->setSuffix(" kb/s");
    Options->addWidget(bitrate_);
    quality_ = new QSpinBox;
    quality_->setRange(0, 100);
    quality_->setValue(85);
    quality_->setPrefix(tr("품질 "));
    Options->addWidget(quality_);
    lossless_ = new QCheckBox(tr("무손실"));
    Options->addWidget(lossless_);
    Options->addStretch();
    auto *Dest = new QHBoxLayout;
    Layout->addLayout(Dest);
    Dest->addWidget(new QLabel(tr("저장 폴더")));
    folder_ = new QLineEdit; hc::theme::BindCodeFont(folder_);
    folder_->setPlaceholderText(tr("각 원본 파일의 폴더"));
    Dest->addWidget(folder_, 1);
    auto *Browse = new QPushButton(tr("찾아보기…"));
    Dest->addWidget(Browse);
    schedule_ = new QComboBox;
    schedule_->addItem(tr("이 창에서 시작"));
    schedule_->addItem(tr("시작 전 대기"));
    auto *Footer = hc::ui::ApplyDialogFrame(this, hc::ui::DialogFrameOptions{});
    message_ = new QLabel;
    message_->setWordWrap(true);
    message_->setTextFormat(Qt::PlainText);
    Footer->addWidget(message_, 1);
    Footer->addWidget(schedule_);
    start_ = new QPushButton(tr("변환 시작"));
    start_->setDefault(true);
    auto *Close = new QPushButton(tr("취소"));
    // 종이색 바닥 줄은 Carbon 시안 .df 순서(취소 · 변환 시작 — 주 단추가 오른쪽 끝). 기본 단추는 그대로, Tab 은 보이는 순서(취소 → 변환 시작).
    if (fm::style::themeColorsFor(this).isPaperFluent()) {
        Footer->addWidget(Close);
        hc::ui::MoveToFooter(Footer, start_, true);
        QWidget::setTabOrder(Close, start_);
    } else {
        hc::ui::MoveToFooter(Footer, start_, true);
        Footer->addWidget(Close);
    }
    connect(Open, &QPushButton::clicked, this, [this] { addFiles(QFileDialog::getOpenFileNames(this, tr("입력 파일 선택"))); });
    connect(Remove, &QPushButton::clicked, this, [this] {
        int I = source_->currentIndex();
        if (I < 0)
            return;
        const auto Path = Id(source_);
        inputPaths_.remove(Path);
        profiles_.remove(Path);
        operations_.remove(Path);
        enabledTracks_.remove(Path);
        cues_.remove(Path);
        shownSource_.clear();
        currentInputs().erase(currentInputs().begin() + I);
        const QSignalBlocker Block(source_);
        source_->removeItem(I);
        setSource();
    });
    connect(Browse, &QPushButton::clicked, this, [this] {
        auto Path = QFileDialog::getExistingDirectory(this, tr("저장 폴더"), folder_->text());
        if (!Path.isEmpty())
            folder_->setText(Path);
    });
    connect(tabs_, &QTabBar::currentChanged, this, [this] { setMode(); });
    connect(action_, &QComboBox::currentIndexChanged, this, [this] { setOperation(); });
    connect(format_, &QComboBox::currentIndexChanged, this, [this] { setFormat(); });
    connect(codec_, &QComboBox::currentIndexChanged, this, [this] {
        encoder_->clear();
        const auto Name = Id(codec_);
        auto List = Encoders(Name);
        if (List.size() > 1)
            encoder_->addItem(tr("자동 (%1)").arg(List.front().name_), "auto:" + Name);
        for (const auto &E : List)
        {
            encoder_->addItem(E.name_, E.name_);
            encoder_->setItemData(encoder_->count() - 1, E.description_, Qt::ToolTipRole);
        }
        encoder_->setEnabled(List.size() > 1);
    });
    connect(source_, &QComboBox::currentIndexChanged, this, [this] { setSource(); });
    connect(attach_, &QPushButton::clicked, this, [this] { attach(); });
    connect(linked_, &QPushButton::clicked, this, [this] {
        auto &Tracks = cues_[Id(source_)];
        if (Tracks.empty())
            return;
        const int Row = std::clamp(tracks_->currentRow(), 0, int(Tracks.size()) - 1);
        const auto Old = Tracks[Row].source_;
        auto New = QFileDialog::getOpenFileName(this, tr("연결 음원 선택"), QFileInfo(Old).absolutePath());
        if (New.isEmpty())
            return;
        for (auto &Track : Tracks)
            if (Track.source_ == Old)
                Track.source_ = New;
        showTracks();
    });
    connect(lossless_, &QCheckBox::toggled, quality_, [this](bool Checked) { quality_->setEnabled(!Checked); });
    connect(start_, &QPushButton::clicked, this, [this] { submit(); });
    connect(Close, &QPushButton::clicked, this, &QDialog::reject);
    setMode();
    addFiles(Paths);
}
bool MediaDialog::event(QEvent *Event)
{
    if (onDismiss_ && (Event->type() == QEvent::ShortcutOverride || Event->type() == QEvent::KeyPress))
    {
        const auto *Key = static_cast<QKeyEvent *>(Event);
        if (Key->keyCombination() == hc::defaults::AuxiliaryShortcut("background"))
        {
            Event->accept();
            if (Event->type() == QEvent::KeyPress && !Key->isAutoRepeat())
                onDismiss_();
            return true;
        }
    }
    return QDialog::event(Event);
}
bool MediaDialog::Deferred() const
{
    return schedule_->currentIndex() == 1;
}
std::vector<Input> &MediaDialog::currentInputs()
{
    return inputsByTab_[tabs_->currentIndex()];
}
void MediaDialog::addFiles(const QStringList &Paths)
{
    if (Paths.isEmpty())
    {
        setSource();
        return;
    }
    struct Loaded
    {
        Input input_;
        std::vector<CueTrack> cue_;
        QMap<QString, Input> audio_;
        QString error_;
    };
    using Results = std::vector<Loaded>;
    auto *Watch = new QFutureWatcher<Results>(this);
    ++pending_;
    start_->setEnabled(false);
    message_->setText(tr("입력 파일 확인 중…"));
    connect(Watch, &QFutureWatcher<Results>::finished, this, [this, Watch] {
        auto Results = Watch->result();
        Watch->deleteLater();
        --pending_;
        QStringList Errors;
        int FirstTab = -1;
        const bool HadSource = source_->currentIndex() >= 0;
        const QSignalBlocker Block(source_);
        for (auto &R : Results)
        {
            const auto Path = R.input_.path_;
            if (!R.error_.isEmpty())
            {
                Errors << QFileInfo(Path).fileName() + " · " + R.error_;
                continue;
            }
            if (inputPaths_.contains(Path))
                continue;
            if (!R.cue_.empty())
            {
                cues_.insert(Path, std::move(R.cue_));
                linkedInputs_.insert(R.audio_);
            }
            const int Tab = InputTab(R.input_);
            if (FirstTab < 0)
                FirstTab = Tab;
            inputsByTab_[Tab].push_back(std::move(R.input_));
            inputPaths_.insert(Path);
            if (Tab != tabs_->currentIndex())
                continue;
            source_->addItem(QFileInfo(Path).fileName(), Path);
            source_->setItemData(source_->count() - 1, Path, Qt::ToolTipRole);
        }
        if (!HadSource && FirstTab >= 0 && FirstTab != tabs_->currentIndex())
            tabs_->setCurrentIndex(FirstTab);
        else
            setSource();
        message_->setText(Errors.join('\n'));
    });
    Watch->setFuture(QtConcurrent::run([Paths]() {
        Results List;
        for (const auto &Path : Paths)
        {
            Loaded R;
            R.input_.path_ = Path;
            if (IsCue(Path) || IsImage(Path))
                R.input_.revision_ = InputPin(Path).Revision();
            if (IsCue(Path))
            {
                if (ReadCue(Path, R.cue_, R.error_))
                    for (const auto &T : R.cue_)
                    {
                        if (R.audio_.contains(T.source_))
                            continue;
                        Input Audio;
                        QString Error;
                        if (Probe(T.source_, Audio, Error))
                            R.audio_.insert(T.source_, std::move(Audio));
                    }
            }
            else if (!IsImage(Path))
                Probe(Path, R.input_, R.error_);
            List.push_back(std::move(R));
        }
        return List;
    }));
}
void MediaDialog::setSource()
{
    const int I = source_->currentIndex();
    if (I >= 0 && I < int(currentInputs().size()))
    {
        const auto &In = currentInputs()[I];
        const bool Changed = shownSource_ != In.path_;
        if (Changed && !shownSource_.isEmpty())
        {
            profiles_[shownSource_] = settings();
            operations_[shownSource_] = Id(action_);
        }
        shownSource_ = In.path_;
        if (IsCue(In.path_))
            action_->setCurrentIndex(action_->findData("cue"));
        else if (Id(action_) == "cue")
            action_->setCurrentIndex(0);
        if (Changed && profiles_.contains(shownSource_))
        {
            const auto P = profiles_.value(shownSource_);
            SelectData(action_, operations_.value(shownSource_));
            SelectData(format_, P.format_);
            SelectData(codec_, P.codec_);
            SelectData(encoder_, P.encoder_);
            SelectData(rate_, P.sampleRate_);
            SelectData(channels_, P.channels_);
            bitrate_->setValue(P.bitRate_ / 1000);
            quality_->setValue(P.imageQuality_);
            lossless_->setChecked(P.lossless_);
        }
    }
    showTracks();
}
void MediaDialog::setMode()
{
    int T = tabs_->currentIndex();
    if (!shownSource_.isEmpty())
    {
        profiles_[shownSource_] = settings();
        operations_[shownSource_] = Id(action_);
        shownSource_.clear();
    }
    const QSignalBlocker Sources(source_);
    source_->clear();
    for (const auto &In : currentInputs())
    {
        source_->addItem(QFileInfo(In.path_).fileName(), In.path_);
        source_->setItemData(source_->count() - 1, In.path_, Qt::ToolTipRole);
    }
    QSignalBlocker Block(action_);
    action_->clear();
    if (T == 0)
    {
        action_->addItem(tr("컨테이너 변환 · 스트림 복사"), "mux");
        action_->addItem(tr("동영상 인코딩"), "video");
        action_->addItem(tr("오디오 추출"), "audioExtract");
        action_->addItem(tr("자막 추출"), "sub");
    }
    if (T == 1)
    {
        action_->addItem(tr("오디오 변환"), "audio");
        action_->addItem(tr("CUE 트랙 분리"), "cue");
    }
    if (T == 2)
        action_->addItem(tr("이미지 변환"), "image");
    setOperation();
    Block.unblock();
    setSource();
}
void MediaDialog::setOperation()
{
    const auto Op = Id(action_);
    QSignalBlocker Block(format_);
    format_->clear();
    if (Op == "image")
    {
        auto Formats = QImageWriter::supportedImageFormats();
        std::sort(Formats.begin(), Formats.end());
        for (const auto &F : Formats)
            format_->addItem(QString::fromLatin1(F).toUpper(), QString::fromLatin1(F));
        const int Png = format_->findData("png");
        if (Png >= 0)
            format_->setCurrentIndex(Png);
    }
    else if (Op == "sub")
    {
        format_->addItem("SubRip (.srt)", "srt");
        format_->addItem("ASS (.ass)", "ass");
        format_->addItem("WebVTT (.vtt)", "webvtt");
        format_->addItem("Matroska (.mks)", "matroska");
    }
    else if (Op == "video" || Op == "mux")
    {
        format_->addItem("Matroska (.mkv)", "matroska");
        format_->addItem("MP4 (.mp4)", "mp4");
        format_->addItem("AVI (.avi)", "avi");
        format_->addItem("WebM (.webm)", "webm");
    }
    else
    {
        format_->addItem("FLAC (.flac)", "flac");
        format_->addItem("AAC (.aac)", "adts");
        format_->addItem("AAC (.m4a)", "ipod");
        format_->addItem("MP3 (.mp3)", "mp3");
        format_->addItem("WAV (.wav)", "wav");
        format_->addItem("Opus (.opus)", "opus");
    }
    setFormat();
    showTracks();
}
void MediaDialog::setFormat()
{
    const auto Op = Id(action_), F = Id(format_);
    bool Encode = Op != "image" && Op != "sub" && Op != "mux";
    codec_->setVisible(Encode);
    codecLabel_->setVisible(Encode);
    encoder_->setVisible(Encode);
    encoderLabel_->setVisible(Encode);
    codec_->clear();
    QStringList Names;
    if (Op == "video")
        Names = F == "webm"  ? QStringList{"vp9", "av1", "vp8"}
                : F == "avi" ? QStringList{"mpeg4", "mjpeg"}
                             : QStringList{"h264", "hevc", "mpeg4", "av1"};
    else if (Encode)
        Names = F == "wav" ? QStringList{"pcm_s16le", "pcm_s24le", "pcm_f32le"}
                           : QStringList{F == "adts" || F == "ipod" ? "aac" : F};
    for (const auto &Name : Names)
        if (!Encoders(Name).empty())
            codec_->addItem(Name, Name);
    codec_->setEnabled(codec_->count() > 1);
    attach_->setVisible(Op == "video" || Op == "mux");
    rate_->setVisible(Encode && Op != "video");
    channels_->setVisible(Encode && Op != "video");
    bitrate_->setVisible(Encode && Op != "video" && F != "wav" && F != "flac");
    QImageWriter Writer;
    Writer.setFormat(F.toLatin1());
    quality_->setVisible(Op == "image" && Writer.supportsOption(QImageIOHandler::Quality));
    lossless_->setVisible(Op == "image" && F == "webp");
    updateStart();
}
QString MediaDialog::directory(const QString &Source) const
{
    return folder_->text().trimmed().isEmpty() ? QFileInfo(Source).absolutePath() : folder_->text().trimmed();
}
void MediaDialog::showTracks()
{
    const int I = source_->currentIndex();
    const bool Valid = I >= 0 && I < int(currentInputs().size());
    const auto Path = Id(source_), Op = Id(action_);
    const bool Cue = Op == "cue";
    QSignalBlocker Block(tracks_);
    disconnect(tracks_, &QTableWidget::itemChanged, this, nullptr);
    tracks_->clear();
    tracks_->setRowCount(0);
    sourceLabel_->setText(Cue ? tr("큐시트") : tr("입력"));
    linkedName_->setVisible(Cue);
    linked_->setVisible(Cue);
    const bool Encodes = Op == "video" || Op == "audio" || Op == "audioExtract" || Op == "cue";
    const bool Supported = format_->count() > 0 && (!Encodes || encoder_->count() > 0);
    updateStart();
    if (!Supported && Valid)
        message_->setText(tr("이 출력 형식을 사용할 수 있는 인코더가 없습니다."));
    heading_->setText(Cue ? tr("트랙 목록") : Op == "image" ? tr("이미지") : tr("스트림 목록"));
    if (!Valid)
        return;
    auto &Enabled = enabledTracks_[Path];
    if (Cue)
    {
        auto &List = cues_[Path];
        if (Enabled.size() != qsizetype(List.size()))
            Enabled = QList<bool>(List.size(), true);
        tracks_->setColumnCount(8);
        tracks_->setHorizontalHeaderLabels({tr("트랙"), tr("제목"), tr("아티스트"), tr("앨범"), tr("앨범 아티스트"), tr("연도"),
                                            tr("장르"), tr("시작 (분:초:프레임)")});
        QStringList Files;
        for (int R = 0; R < int(List.size()); ++R)
        {
            const auto &T = List[R];
            tracks_->insertRow(R);
            auto *Check = Cell(T.number_);
            Check->setCheckState(Enabled[R] ? Qt::Checked : Qt::Unchecked);
            Check->setToolTip(T.source_);
            tracks_->setItem(R, 0, Check);
            int C = 1;
            for (const auto &Field : {T.title_, T.artist_, T.album_, T.albumArtist_, T.date_, T.genre_})
                tracks_->setItem(R, C++, Cell(Field, true));
            tracks_->setItem(R, 7,
                             Cell(QString("%1:%2:%3")
                                      .arg(T.beginCd_ / 4500, 2, 10, QChar('0'))
                                      .arg(T.beginCd_ / 75 % 60, 2, 10, QChar('0'))
                                      .arg(T.beginCd_ % 75, 2, 10, QChar('0'))));
            Files << QFileInfo(T.source_).fileName();
        }
        Files.removeDuplicates();
        linkedName_->setText(Files.size() == 1 ? Files.first() : tr("음원 %1개").arg(Files.size()));
        linkedName_->setToolTip(Files.join('\n'));
        connect(tracks_, &QTableWidget::itemChanged, this, [this, Path](QTableWidgetItem *Item) {
            auto &T = cues_[Path][Item->row()];
            switch (Item->column())
            {
            case 0:
                enabledTracks_[Path][Item->row()] = Item->checkState() == Qt::Checked;
                updateStart();
                break;
            case 1:
                T.title_ = Item->text();
                break;
            case 2:
                T.artist_ = Item->text();
                break;
            case 3:
                T.album_ = Item->text();
                break;
            case 4:
                T.albumArtist_ = Item->text();
                break;
            case 5:
                T.date_ = Item->text();
                break;
            case 6:
                T.genre_ = Item->text();
                break;
            }
        });
    }
    else if (Op == "image")
    {
        tracks_->setColumnCount(2);
        tracks_->setHorizontalHeaderLabels({tr("파일"), tr("크기")});
        for (const auto &In : currentInputs())
            if (IsImage(In.path_))
            {
                const auto Size = QImageReader(In.path_).size();
                int R = tracks_->rowCount();
                tracks_->insertRow(R);
                tracks_->setItem(R, 0, Cell(QFileInfo(In.path_).fileName()));
                tracks_->setItem(R, 1, Cell(QString("%1 × %2").arg(Size.width()).arg(Size.height())));
            }
    }
    else
    {
        auto &List = currentInputs()[I].streams_;
        if (Enabled.size() != qsizetype(List.size()))
            Enabled = QList<bool>(List.size(), true);
        tracks_->setColumnCount(6);
        tracks_->setHorizontalHeaderLabels(
            {tr("포함"), tr("원본 파일"), tr("코덱"), tr("언어"), tr("기본값"), tr("스트림 처리")});
        for (int K = 0; K < int(List.size()); ++K)
        {
            const auto &S = List[K];
            if ((Op == "audio" || Op == "audioExtract") && S.type_ != "audio")
                continue;
            if (Op == "sub" && S.type_ != "subtitle")
                continue;
            int R = tracks_->rowCount();
            tracks_->insertRow(R);
            auto *Check = Cell(QString("#%1 %2").arg(S.index_).arg(S.type_));
            Check->setData(Qt::UserRole, K);
            Check->setCheckState(Enabled[K] ? Qt::Checked : Qt::Unchecked);
            tracks_->setItem(R, 0, Check);
            tracks_->setItem(R, 1, Cell(QFileInfo(S.path_).fileName()));
            tracks_->setItem(R, 2, Cell(S.codec_));
            auto *Lang = new QComboBox;
            Lang->setEditable(true);
            Lang->addItems({"und", "kor", "eng", "jpn", "zho", "fra", "deu", "spa"});
            Lang->setCurrentText(S.language_);
            tracks_->setCellWidget(R, 3, Lang);
            connect(Lang, &QComboBox::currentTextChanged, this,
                    [this, I, K](const QString &Value) { currentInputs()[I].streams_[K].language_ = Value.trimmed(); });
            auto *Default = Cell({});
            Default->setCheckState(S.default_ ? Qt::Checked : Qt::Unchecked);
            tracks_->setItem(R, 4, Default);
            if ((Op == "video" || Op == "mux") && S.type_ != "video")
            {
                auto *MethodBox = new QComboBox;
                MethodBox->addItem(tr("원본 복사"), QString{});
                const auto Types = S.type_ == "audio" ? QStringList{"aac", "flac", "opus", "mp3"}
                                                      : QStringList{"subrip", "ass", "mov_text", "webvtt"};
                for (const auto &Type : Types)
                {
                    const auto Candidates = Encoders(Type);
                    if (Candidates.empty())
                        continue;
                    if (Candidates.size() > 1)
                        MethodBox->addItem(Type + tr(" · 자동"), "auto:" + Type);
                    for (const auto &Impl : Candidates)
                        MethodBox->addItem(Impl.name_, Impl.name_);
                }
                MethodBox->setCurrentIndex(std::max(0, MethodBox->findData(S.encoder_)));
                tracks_->setCellWidget(R, 5, MethodBox);
                connect(MethodBox, &QComboBox::currentIndexChanged, this, [this, I, K, MethodBox] {
                    auto &T = currentInputs()[I].streams_[K];
                    T.encoder_ = Id(MethodBox);
                    T.method_ = T.encoder_.isEmpty() ? Method::Copy : Method::Encode;
                });
            }
            else
                tracks_->setItem(R, 5, Cell(Op == "mux" || Op == "sub" ? tr("원본 복사") : tr("출력 설정")));
        }
        connect(tracks_, &QTableWidget::itemChanged, this, [this, I, Path](QTableWidgetItem *Item) {
            const int K = tracks_->item(Item->row(), 0)->data(Qt::UserRole).toInt();
            if (Item->column() == 0)
            {
                enabledTracks_[Path][K] = Item->checkState() == Qt::Checked;
                updateStart();
                return;
            }
            if (Item->column() != 4)
                return;
            auto &List = currentInputs()[I].streams_;
            List[K].default_ = Item->checkState() == Qt::Checked;
            if (!List[K].default_)
                return;
            const QSignalBlocker Guard(tracks_);
            for (int R = 0; R < tracks_->rowCount(); ++R)
            {
                const int J = tracks_->item(R, 0)->data(Qt::UserRole).toInt();
                if (J != K && List[J].type_ == List[K].type_)
                {
                    List[J].default_ = false;
                    tracks_->item(R, 4)->setCheckState(Qt::Unchecked);
                }
            }
        });
    }
    tracks_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    tracks_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
}
void MediaDialog::updateStart()
{
    const auto Op = Id(action_);
    const bool Encodes = Op == "video" || Op == "audio" || Op == "audioExtract" || Op == "cue";
    bool Ready = !pending_ && !currentInputs().empty() && format_->count() && (!Encodes || encoder_->count());
    bool HasInput = false;
    for (const auto &In : currentInputs())
    {
        if (IsCue(In.path_) != (Op == "cue"))
            continue;
        HasInput = true;
        const auto Checks = enabledTracks_.value(In.path_);
        bool Found = false;
        if (Op == "image")
            Found = IsImage(In.path_);
        else if (Op == "cue")
        {
            const auto Cue = cues_.constFind(In.path_);
            if (Cue != cues_.cend())
                for (int I = 0; I < int(Cue->size()); ++I)
                    Found |= Checks.value(I, true);
        }
        else
            for (int I = 0; I < int(In.streams_.size()); ++I)
            {
                const auto &Type = In.streams_[I].type_;
                if (Op == "sub" && Type != "subtitle")
                    continue;
                if ((Op == "audio" || Op == "audioExtract") && Type != "audio")
                    continue;
                Found |= Checks.value(I, true);
            }
        Ready &= Found;
    }
    start_->setEnabled(Ready && HasInput);
}
void MediaDialog::attach()
{
    const int I = source_->currentIndex();
    if (I < 0)
        return;
    auto &In = currentInputs()[I];
    auto &Enabled = enabledTracks_[In.path_];
    for (const auto &Path : QFileDialog::getOpenFileNames(this, tr("내장할 오디오·자막 선택")))
    {
        Input Extra;
        QString Error;
        if (!Probe(Path, Extra, Error))
        {
            message_->setText(Error);
            continue;
        }
        for (auto S : Extra.streams_)
        {
            if (S.type_ != "audio" && S.type_ != "subtitle")
                continue;
            if (std::any_of(In.streams_.begin(), In.streams_.end(),
                            [&](const Stream &Old) { return Old.path_ == S.path_ && Old.index_ == S.index_; }))
                continue;
            S.default_ = false;
            In.streams_.push_back(std::move(S));
            Enabled.append(true);
        }
    }
    showTracks();
}
Output MediaDialog::settings() const
{
    Output P;
    P.format_ = Id(format_);
    P.codec_ = Id(codec_);
    P.encoder_ = Id(encoder_);
    P.sampleRate_ = rate_->isHidden() ? 0 : rate_->currentData().toInt();
    P.channels_ = channels_->isHidden() ? 0 : channels_->currentData().toInt();
    P.bitRate_ = bitrate_->isHidden() ? 0 : bitrate_->value() * 1000;
    P.imageQuality_ = quality_->value();
    P.lossless_ = P.format_ == "webp" && lossless_->isChecked();
    return P;
}
void MediaDialog::submit()
{
    const auto ActiveOp = Id(action_);
    const auto Current = settings();
    auto Fail = [this](const QString &Why) { message_->setText(Why); };
    if (ActiveOp != "mux" && ActiveOp != "sub" && ActiveOp != "image" && Current.encoder_.isEmpty())
    {
        Fail(tr("이 형식의 인코더를 사용할 수 없습니다."));
        return;
    }

    std::vector<Output> Plans;
    QSet<QString> Reserved;
    const auto Key = [](const QString &Path) { return QDir::cleanPath(QFileInfo(Path).absoluteFilePath()).toCaseFolded(); };
    for (const auto &Inputs : inputsByTab_)
        for (const auto &In : Inputs)
        {
            Reserved.insert(Key(In.path_));
            for (const auto &S : In.streams_)
                Reserved.insert(Key(S.path_));
        }
    for (const auto &List : cues_)
        for (const auto &T : List)
            Reserved.insert(Key(T.source_));
    auto Add = [&](Output P, QString Base, const QString &Root) {
        const auto F = P.format_;
        const QString Ext = F == "matroska" ? (P.kind_ == Kind::Video ? "mkv" : "mks")
                            : F == "ipod"   ? "m4a"
                            : F == "adts"   ? "aac"
                            : F == "webvtt" ? "vtt"
                                            : F;
        QDir Dir(directory(Root));
        if (!Dir.exists() || !Dir.isAbsolute())
        {
            Fail(tr("저장 폴더를 확인하세요. %1").arg(Dir.path()));
            return false;
        }
        Base = SafeFileName(Base);
        auto Path = Dir.filePath(Base + '.' + Ext);
        for (int N = 2; Reserved.contains(Key(Path)); ++N)
            Path = Dir.filePath(Base + QString(" (%1).").arg(N) + Ext);
        for (const auto &In : currentInputs())
            if (In.path_ == Root)
                P.inputRevisions_.insert(Root, In.revision_);
        for (const auto &S : P.streams_)
            P.inputRevisions_.insert(S.path_, S.revision_);
        Reserved.insert(Key(Path));
        P.destination_ = Path;

        Plans.push_back(std::move(P));
        return true;
    };
    for (const auto &In : currentInputs())
    {
        const auto Path = In.path_;
        if (IsCue(Path) != (ActiveOp == "cue"))
            continue;
        const bool Saved = Path != shownSource_ && profiles_.contains(Path);
        const auto Config = Saved ? profiles_.value(Path) : Current;
        const auto Op = Saved ? operations_.value(Path) : ActiveOp;
        const auto F = Config.format_, EncoderName = Config.encoder_;
        const auto Base = QFileInfo(Path).completeBaseName();
        auto Enabled = enabledTracks_.value(Path);
        if (Op == "cue" && IsCue(Path))
        {
            auto &Probed = linkedInputs_;
            const auto &List = cues_[Path];
            for (int K = 0; K < int(List.size()); ++K)
            {
                if (!Enabled.value(K, true))
                    continue;
                const auto &T = List[K];
                QString Error;
                if (!Probed.contains(T.source_))
                {
                    Input Source;
                    if (!Probe(T.source_, Source, Error))
                    {
                        Fail(T.source_ + " · " + Error);
                        return;
                    }
                    Probed.insert(T.source_, Source);
                }
                const auto &Source = Probed[T.source_];
                auto Audio = std::find_if(Source.streams_.begin(), Source.streams_.end(),
                                          [](const Stream &S) { return S.type_ == "audio"; });
                if (Audio == Source.streams_.end())
                {
                    Fail(tr("연결 파일에 오디오가 없습니다."));
                    return;
                }
                Output P = Config;
                P.kind_ = Kind::Cue;
                P.cuePath_ = Path;
                P.source_ = T.source_;
                P.beginCd_ = T.beginCd_;
                P.endCd_ = T.endCd_;

                P.durationUs_ =
                    T.endCd_ < 0 ? Source.durationUs_ - T.beginCd_ * 1000000 / 75 : (T.endCd_ - T.beginCd_) * 1000000 / 75;
                P.tags_ = {{"track", T.number_},
                           {"title", T.title_},
                           {"album", T.album_},
                           {"artist", T.artist_},
                           {"album_artist", T.albumArtist_},
                           {"genre", T.genre_},
                           {"date", T.date_}};
                auto S = *Audio;
                S.method_ = Method::Encode;
                S.encoder_ = EncoderName;
                P.streams_.push_back(S);
                if (!Add(std::move(P), T.number_ + " - " + T.title_, Path))
                    return;
            }
        }
        else if (Op == "image" && IsImage(Path))
        {
            Output P = Config;
            P.kind_ = Kind::Image;
            P.source_ = Path;

            if (!Add(std::move(P), Base, Path))
                return;
        }
        else if (Op != "cue" && Op != "image" && !IsImage(Path) && !IsCue(Path))
        {
            Output P = Config;
            P.kind_ = (Op == "mux" || Op == "video") ? Kind::Video : Kind::Audio;
            P.source_ = Path;
            P.durationUs_ = In.durationUs_;
            P.tags_ = In.tags_;

            std::vector<Stream> Selected;
            for (int K = 0; K < int(In.streams_.size()); ++K)
            {
                auto S = In.streams_[K];
                if (!Enabled.value(K, true))
                    continue;
                if ((Op == "audio" || Op == "audioExtract") && S.type_ != "audio")
                    continue;
                if (Op == "sub" && S.type_ != "subtitle")
                    continue;
                if (Op == "sub")
                {
                    S.encoder_.clear();
                    S.method_ = Method::Copy;
                    const auto Desired = F == "srt" ? QStringLiteral("subrip") : F;
                    if (F != "matroska" && Desired != S.codec_)
                    {
                        if (Encoders(Desired).empty())
                        {
                            Fail(tr("지원하는 자막 인코더가 없습니다."));
                            return;
                        }
                        S.method_ = Method::Encode;
                        S.encoder_ = "auto:" + Desired;
                    }
                }
                if (Op == "audio" || Op == "audioExtract" || (Op == "video" && S.type_ == "video"))
                {
                    S.method_ = Method::Encode;
                    S.encoder_ = EncoderName;
                }
                Selected.push_back(S);
            }
            if (Selected.empty())
            {
                Fail(tr("%1에서 출력할 스트림을 선택하세요.").arg(Base));
                return;
            }
            if (P.kind_ == Kind::Video)
            {
                P.streams_ = std::move(Selected);
                if (!Add(std::move(P), Base, Path))
                    return;
            }
            else
                for (const auto &S : Selected)
                {
                    P.streams_ = {S};
                    if (!Add(P, Selected.size() > 1 ? Base + QString(" - %1 %2").arg(S.index_).arg(S.language_) : Base, Path))
                        return;
                }
        }
        else
        {
            Fail(tr("선택한 작업과 입력 파일의 유형이 다릅니다. %1").arg(Path));
            return;
        }
    }
    if (Plans.empty())
    {
        Fail(tr("변환할 파일이나 트랙을 선택하세요."));
        return;
    }
    outputs_ = std::move(Plans);
    if (onStart_)
        onStart_();
    else
        accept();
}
} // namespace hc::media
