#pragma once

#include <QByteArray>
#include <QObject>
#include <memory>

class QAudioSource;
class QIODevice;

// Produces bounded, in-memory PCM with interleaved signed 16-bit samples.
class VoiceRecorder : public QObject {
    Q_OBJECT

public:
    explicit VoiceRecorder(QObject* parent = nullptr);
    ~VoiceRecorder() override;

    void start();
    void stop();
    void cancel();

signals:
    void recordingChanged(bool recording);
    void audioReady(QByteArray pcm, int sampleRate, int channels);
    void failed(const QString& message);

private:
    void startCapture();
    void readAvailable();
    void closeCapture();

    std::unique_ptr<QAudioSource> m_source;
    QIODevice* m_input = nullptr;
    QByteArray m_pcm;
    qsizetype m_maxBytes = 0;
    bool m_waitingForPermission = false;
    bool m_permissionCancelled = false;
};
