#pragma once

#include "VoiceRecorder.h"

#include <QFutureWatcher>
#include <QStringList>

class VoiceInput : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool recording READ recording NOTIFY stateChanged)
    Q_PROPERTY(bool transcribing READ transcribing NOTIFY stateChanged)
    Q_PROPERTY(bool cancelling READ cancelling NOTIFY stateChanged)
    Q_PROPERTY(QString modelDirectory READ modelDirectory CONSTANT)

public:
    explicit VoiceInput(const QString& dataDirectory, QObject* parent = nullptr);
    ~VoiceInput() override;

    bool available() const;
    bool recording() const { return m_recording; }
    bool transcribing() const { return m_transcribing; }
    bool cancelling() const { return m_cancelled; }
    QString modelDirectory() const { return m_modelDirectory; }

    Q_INVOKABLE QStringList models() const;
    Q_INVOKABLE void start(const QString& model, const QString& language);
    Q_INVOKABLE void stop();
    Q_INVOKABLE void cancel();

signals:
    void stateChanged();
    void transcriptReady(const QString& text);
    void failed(const QString& message);

private:
    struct ModelCache;
    void transcribe(QByteArray pcm, int sampleRate, int channels);

    VoiceRecorder m_recorder;
    QFutureWatcher<QPair<QString, QString>> m_worker;
    std::unique_ptr<ModelCache> m_cache;
    QString m_modelDirectory;
    QString m_model;
    QString m_language;
    bool m_recording = false;
    bool m_transcribing = false;
    bool m_cancelled = false;
};
