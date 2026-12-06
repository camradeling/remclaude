#include "VoiceModel.h"

#include <QFile>
#include <QStringList>
#include <whisper.h>

VoiceModel::~VoiceModel() = default;

void VoiceModel::FreeContext::operator()(whisper_context* context) const
{
    whisper_free(context);
}

bool VoiceModel::load(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;

    // QFile reads both ordinary files and Android assets without staging a
    // copy on disk. Whisper consumes the reader synchronously during init.
    bool readFailed = false;
    struct Reader { QFile& file; bool& failed; } reader{file, readFailed};
    whisper_model_loader loader{};
    loader.context = &reader;
    loader.read = [](void* context, void* buffer, size_t length) -> size_t {
        auto& input = *static_cast<Reader*>(context);
        const auto count = input.file.read(static_cast<char*>(buffer), static_cast<qint64>(length));
        if (count < 0) input.failed = true;
        return count < 0 ? 0 : static_cast<size_t>(count);
    };
    loader.eof = [](void* context) {
        const auto& input = *static_cast<Reader*>(context);
        return input.failed || input.file.atEnd();
    };
    loader.close = [](void*) {};
    m_context.reset(whisper_init_with_params(&loader, whisper_context_default_params()));
    if (readFailed) m_context.reset();
    return bool(m_context);
}

bool VoiceModel::transcribe(const float* samples, int count, const QString& language, QString& text)
{
    if (!m_context) return false;
    const QByteArray code = language.toUtf8();
    auto params = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    params.language = code.constData();
    params.translate = false;
    params.print_progress = false;
    params.print_realtime = false;
    params.n_threads = 4;
    if (whisper_full(m_context.get(), params, samples, count) != 0) return false;
    QStringList parts;
    for (int i = 0; i < whisper_full_n_segments(m_context.get()); ++i) {
        const auto part = QString::fromUtf8(whisper_full_get_segment_text(m_context.get(), i)).trimmed();
        if (!part.isEmpty()) parts.append(part);
    }
    text = parts.join(QLatin1Char(' '));
    return true;
}
