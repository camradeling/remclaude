# Voice prompts in Remai

Add a microphone button beside **Send** in the Android and Linux clients. Tap to record, tap again to stop, then review and edit the transcript in the prompt field. **Send** submits the draft through the existing text prompt path for both Codex and Claude. Audio stays on the client. [Remai prompt composer](../gui/qml/ChatScreen.qml)

## Approach from Confucius and DoramaPlus

Confucius plans to capture 16 kHz PCM, transcribe with a quantized Whisper model, and display separate recording and transcription states. Remai can use that capture format and those states with explicit foreground recording controls. [Confucius Whisper integration plan](../../confucius/PLAN.md#phase-3--whisper-stt-integration)

DoramaPlus wraps the shared `WhisperEngine` in a Qt adapter and runs inference on a worker thread. The engine accepts 16 kHz mono float PCM and returns text segments. Remai can feed it microphone samples directly and join the segments into a single draft. The shared library currently links both Whisper and llama.cpp, so expose a Whisper-only build target before integrating it. [DoramaPlus adapter](../../doramaplus/core/src/WhisperAdapter.cpp) · [Shared engine build](../../doramaplus/third_party/sinophone-engine/CMakeLists.txt)

## Implementation

1. Add foreground microphone capture with Qt Multimedia. Request Android microphone permission on first use. Keep one bounded audio buffer in RAM and release it as soon as inference finishes, fails, or is canceled. Release it immediately if recording is canceled before inference. Disable other in-app controls while recording or transcribing and keep Stop and Cancel available where applicable. Discard the recording if the app leaves the foreground during capture.
2. Convert the recording to 16 kHz mono PCM and run Whisper on a worker thread. Development builds can select among compatible model files and benchmark them on the phone. Release builds ship exactly one selected model in the app package, use the bundled model at runtime, and change it through app updates. Open the packaged model directly where supported so installation does not require a second persistent copy. Use automatic language detection and offer a language override for short prompts.
3. Insert the transcript into the draft that started the recording and preserve any typed text. Bind each operation to its originating profile and session so lifecycle changes cannot redirect the result. Let the user review the text and send it explicitly.

## Milestones

1. Dictate one real prompt on the Poco, review it, and send it. Measure the time from Stop to editable text and use the development model selector to choose the release model.
2. Add **Replace draft by voice**. Keep the current draft until a new recording yields a nonempty transcript. Replace the full draft at that point and let the user edit it before sending. Cancel or failure preserves the previous draft. This gives the first version of voice editing a full-draft replacement workflow.

## Verification

Test on Android and Linux with short prompts that include filenames and code identifiers. Verify that repeated recordings leave no audio files, the release APK transcribes offline with its bundled model, and other in-app controls stay disabled during capture and inference. Check that cancel, denied permission, a model-load error, and empty speech preserve the draft. Verify that sending the edited or replaced text follows the same path as a typed prompt.

Android keyboard dictation, where available, can exercise the review-and-send flow before the in-app microphone is built.

## Development build

Set `REMAI_WHISPER_ENGINE_DIR` in the GUI CMake cache to a Sinophone Engine checkout with its `third_party/whisper.cpp` submodule initialized. This enables the microphone and builds only the shared Whisper wrapper and its dependencies.

Place compatible Whisper `.bin` models in the client's `voice-models` directory. On Linux this is usually `~/.local/share/remclaude/voice-models/`. On Android the app uses its app-specific files directory under `/sdcard/Android/data/org.camradeling.remclaude/files/` when available, so development models can be copied via ADB. The microphone button shows the model directory if it cannot find a model. With multiple models present, it opens a chooser before recording.

The development build lets you discard the result of a running transcription. The shared Whisper wrapper runs the inference to completion in the worker before releasing its sample buffer.
