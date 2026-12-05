#include "VoiceRecorder.h"

#include <QAudioDevice>
#include <QAudioSource>
#include <QGuiApplication>
#include <QIODevice>
#include <QMediaDevices>
#include <utility>

#ifdef Q_OS_ANDROID
#include <QPermissions>
#endif

namespace {
constexpr int sampleRate = 16000;
constexpr int maxSeconds = 60;
}

VoiceRecorder::VoiceRecorder(QObject* parent) : QObject(parent)
{
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive && m_source) cancel();
    });
}

VoiceRecorder::~VoiceRecorder() = default;

void VoiceRecorder::start()
{
    if (m_source || m_waitingForPermission) return;
#ifdef Q_OS_ANDROID
    const QMicrophonePermission permission;
    if (qApp->checkPermission(permission) == Qt::PermissionStatus::Undetermined) {
        m_waitingForPermission = true;
        m_permissionCancelled = false;
        qApp->requestPermission(permission, this, [this](const QPermission& result) {
            m_waitingForPermission = false;
            if (m_permissionCancelled) return;
            if (result.status() == Qt::PermissionStatus::Granted)
                startCapture();
            else
                emit failed(tr("Microphone permission was denied."));
        });
        return;
    }
    if (qApp->checkPermission(permission) != Qt::PermissionStatus::Granted) {
        emit failed(tr("Microphone permission was denied."));
        return;
    }
#endif
    startCapture();
}

void VoiceRecorder::startCapture()
{
    if (QGuiApplication::applicationState() != Qt::ApplicationActive) return;
    const auto device = QMediaDevices::defaultAudioInput();
    QAudioFormat format;
    format.setSampleRate(sampleRate);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    if (!device.isNull() && !device.isFormatSupported(format)) {
        format = device.preferredFormat();
        format.setSampleFormat(QAudioFormat::Int16);
    }
    if (device.isNull() || !device.isFormatSupported(format)) {
        emit failed(tr("No compatible microphone is available."));
        return;
    }

    m_maxBytes = format.bytesForDuration(maxSeconds * 1000000);
    m_source = std::make_unique<QAudioSource>(device, format);
    m_input = m_source->start();
    if (!m_input || m_source->error() != QAudio::NoError) {
        m_input = nullptr;
        m_source.reset();
        emit failed(tr("Could not start the microphone."));
        return;
    }
    connect(m_input, &QIODevice::readyRead, this, [this] {
        readAvailable();
        if (m_pcm.size() == m_maxBytes) stop();
    }, Qt::QueuedConnection);
    connect(m_source.get(), &QAudioSource::stateChanged, this, [this](auto state) {
        if (!m_source || state != QAudio::StoppedState ||
            m_source->error() == QAudio::NoError) return;
        cancel();
        emit failed(tr("Microphone recording stopped unexpectedly."));
    }, Qt::QueuedConnection);
    emit recordingChanged(true);
}

void VoiceRecorder::readAvailable()
{
    if (m_input && m_pcm.size() < m_maxBytes)
        m_pcm.append(m_input->read(m_maxBytes - m_pcm.size()));
}

void VoiceRecorder::stop()
{
    if (!m_source) return;
    readAvailable();
    auto pcm = std::exchange(m_pcm, {});
    const auto format = m_source->format();
    pcm.chop(pcm.size() % format.bytesPerFrame());
    closeCapture();
    if (!pcm.isEmpty())
        emit audioReady(std::move(pcm), format.sampleRate(), format.channelCount());
}

void VoiceRecorder::cancel()
{
    m_permissionCancelled = m_waitingForPermission;
    if (!m_source) return;
    m_pcm.clear();
    closeCapture();
}

void VoiceRecorder::closeCapture()
{
    m_input = nullptr;
    m_source->stop();
    m_source.reset();
    emit recordingChanged(false);
}
