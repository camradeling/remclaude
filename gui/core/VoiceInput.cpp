#include "VoiceInput.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QtConcurrentRun>
#include <utility>

#ifdef REMAI_HAS_WHISPER
#include <sinophone/WhisperEngine.h>
#include <algorithm>
#include <cstring>
#endif

Q_LOGGING_CATEGORY(voiceTiming, "remai.voice.timing")

struct VoiceInput::ModelCache {
#ifdef REMAI_HAS_WHISPER
    std::unique_ptr<sinophone::WhisperEngine> engine;
    QString path;
    QDateTime modified;
    qint64 size = 0;
#endif
};

VoiceInput::VoiceInput(const QString& dataDirectory, QObject* parent)
    : QObject(parent), m_cache(std::make_unique<ModelCache>()),
      m_modelDirectory(QDir(dataDirectory).filePath(QStringLiteral("voice-models")))
{
    connect(&m_recorder, &VoiceRecorder::recordingChanged, this, [this](bool recording) {
        m_recording = recording;
        emit stateChanged();
    });
    connect(&m_recorder, &VoiceRecorder::failed, this, &VoiceInput::failed);
    connect(&m_recorder, &VoiceRecorder::audioReady, this, &VoiceInput::transcribe);
    connect(&m_worker, &QFutureWatcherBase::finished, this, [this] {
        const auto result = m_worker.result();
        m_transcribing = false;
        const bool cancelled = std::exchange(m_cancelled, false);
        emit stateChanged();
        if (cancelled) return;
        if (!result.second.isEmpty())
            emit failed(result.second);
        else if (result.first.isEmpty())
            emit failed(tr("No speech was transcribed."));
        else
            emit transcriptReady(result.first);
    });
}

VoiceInput::~VoiceInput()
{
    m_worker.waitForFinished();
}

bool VoiceInput::available() const
{
#ifdef REMAI_HAS_WHISPER
    return true;
#else
    return false;
#endif
}

QStringList VoiceInput::models() const
{
    return QDir(m_modelDirectory).entryList({QStringLiteral("*.bin")},
                                           QDir::Files | QDir::Readable, QDir::Name);
}

void VoiceInput::start(const QString& model)
{
    if (!available() || m_recording || m_transcribing || !models().contains(model)) return;
    m_model = QDir(m_modelDirectory).filePath(model);
    m_recorder.start();
}

void VoiceInput::stop()
{
    m_recorder.stop();
}

void VoiceInput::cancel()
{
    m_recorder.cancel();
    if (m_transcribing && !m_cancelled) {
        m_cancelled = true;
        emit stateChanged();
    }
}

void VoiceInput::transcribe(QByteArray pcm, int sampleRate, int channels)
{
#ifdef REMAI_HAS_WHISPER
    m_transcribing = true;
    emit stateChanged();
    m_worker.setFuture(QtConcurrent::run([cache = m_cache.get(), model = m_model,
                                         pcm = std::move(pcm), sampleRate, channels]() mutable
                                             -> QPair<QString, QString> {
        QElapsedTimer timer;
        timer.start();
        constexpr qsizetype whisperRate = 16000;
        const qsizetype frameCount = pcm.size() / (channels * sizeof(qint16));
        const qsizetype sampleCount = frameCount * whisperRate / sampleRate;
        if (sampleCount == 0) return {};
        std::vector<float> samples(sampleCount);
        for (qsizetype i = 0; i < sampleCount; ++i) {
            const qsizetype first = i * sampleRate / whisperRate;
            const qsizetype end = std::max(first + 1, (i + 1) * sampleRate / whisperRate);
            float sum = 0;
            for (qsizetype j = first * channels; j < end * channels; ++j) {
                qint16 sample;
                std::memcpy(&sample, pcm.constData() + j * sizeof(sample), sizeof(sample));
                sum += sample;
            }
            samples[i] = sum / (32768.0f * (end - first) * channels);
        }
        pcm.clear();
        const qint64 prepareMs = timer.restart();
        const QFileInfo info(model);
        const auto modified = info.lastModified();
        const bool cached = cache->engine && cache->path == model &&
                            cache->modified == modified && cache->size == info.size() && info.isFile();
        if (!cached) {
            cache->engine.reset();
            auto engine = std::make_unique<sinophone::WhisperEngine>();
            if (!engine->loadModel(QFile::encodeName(model).toStdString()))
                return {{}, tr("Could not load the Whisper model.")};
            cache->engine = std::move(engine);
            cache->path = model;
            cache->modified = modified;
            cache->size = info.size();
        }
        const qint64 loadMs = timer.restart();
        QStringList parts;
        for (const auto& segment : cache->engine->transcribe(samples.data(), static_cast<int>(sampleCount)))
            parts.append(QString::fromStdString(segment.text));
        qCInfo(voiceTiming) << "audio_ms" << sampleCount * 1000 / whisperRate
                            << "cached_model" << cached << "prepare_ms" << prepareMs
                            << "load_ms" << loadMs << "inference_ms" << timer.elapsed();
        if (!cache->engine->lastError().empty()) {
            cache->engine.reset();
            return {{}, tr("Whisper transcription failed.")};
        }
        return {parts.join(QLatin1Char(' ')).trimmed(), {}};
    }));
#else
    Q_UNUSED(pcm);
    Q_UNUSED(sampleRate);
    Q_UNUSED(channels);
#endif
}
