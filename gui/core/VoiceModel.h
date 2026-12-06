#pragma once

#include <QString>
#include <memory>

struct whisper_context;

class VoiceModel {
public:
    ~VoiceModel();
    bool load(const QString& path);
    bool transcribe(const float* samples, int count, const QString& language, QString& text);

private:
    struct FreeContext {
        void operator()(whisper_context* context) const;
    };
    std::unique_ptr<whisper_context, FreeContext> m_context;
};
