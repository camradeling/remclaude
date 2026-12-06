# Voice prompts in Remai

Add a microphone button beside **Send** in the Android and Linux clients. Tap to record, tap again to stop, then review and edit the transcript in the prompt field. **Send** submits the draft through the existing text prompt path for both Codex and Claude. Audio stays on the client. [Remai prompt composer](../gui/qml/ChatScreen.qml)

## Approach from Confucius and DoramaPlus

Confucius plans to capture 16 kHz PCM, transcribe with a quantized Whisper model, and display separate recording and transcription states. Remai can use that capture format and those states with explicit foreground recording controls. [Confucius Whisper integration plan](../../confucius/PLAN.md#phase-3--whisper-stt-integration)

DoramaPlus wraps the shared `WhisperEngine` in a Qt adapter and runs inference on a worker thread. Remai follows the same approach with 16 kHz mono float PCM and joins the returned segments into one draft. Remai builds whisper.cpp from the same checkout and uses a small Qt file reader for both local model files and APK assets. [DoramaPlus adapter](../../doramaplus/core/src/WhisperAdapter.cpp) · [Remai model reader](../gui/core/VoiceModel.cpp)

## Implementation

1. Add foreground microphone capture with Qt Multimedia. Request Android microphone permission on first use. Keep one bounded audio buffer in RAM and release it as soon as inference finishes, fails, or is canceled. Release it immediately if recording is canceled before inference. Disable other in-app controls while recording or transcribing and keep Stop and Cancel available where applicable. Discard the recording if the app leaves the foreground during capture.
2. Convert the recording to 16 kHz mono PCM and run Whisper on a worker thread. Development builds can select among compatible model files and benchmark them on the phone. Release builds ship exactly one selected model in the app package, use the bundled model at runtime, and change it through app updates. Open the packaged model directly where supported so installation does not require a second persistent copy. Default to English and offer automatic language detection and explicit language choices.
3. Insert the transcript into the draft that started the recording and preserve any typed text. Bind each operation to its originating profile and session so lifecycle changes cannot redirect the result. Let the user review the text and send it explicitly.

## Milestones

1. Dictate one real prompt on the Poco, review it, and send it. Measure the time from Stop to editable text and use the development model selector to choose the release model.
2. Add **Replace draft by voice**. Keep the current draft until a new recording yields a nonempty transcript. Replace the full draft at that point and let the user edit it before sending. Cancel or failure preserves the previous draft. This gives the first version of voice editing a full-draft replacement workflow.

## Verification

Test on Android and Linux with short prompts that include filenames and code identifiers. Verify that repeated recordings leave no audio files, the release APK transcribes offline with its bundled model, and other in-app controls stay disabled during capture and inference. Check that cancel, denied permission, a model-load error, and empty speech preserve the draft. Verify that sending the edited or replaced text follows the same path as a typed prompt.

Android keyboard dictation, where available, can exercise the review-and-send flow before the in-app microphone is built.

## Development build

Set `REMAI_WHISPER_ENGINE_DIR` in the GUI CMake cache to a Sinophone Engine checkout with its `third_party/whisper.cpp` submodule initialized. This enables the microphone and builds Whisper with its dependencies.

Place compatible Whisper `.bin` models in the client's `voice-models` directory. On Linux this is usually `~/.local/share/remclaude/voice-models/`. On Android the app uses its app-specific files directory under `/sdcard/Android/data/org.camradeling.remclaude/files/` when available, so development models can be copied via ADB. The microphone button shows the model directory if it cannot find a model. With multiple models present, it opens a chooser before recording.

The development build lets you discard the result of a running transcription. Inference runs to completion in the worker before releasing its sample buffer.

## Android release with a bundled model

Use a separate Android build directory for the bundled release. Configure it with `REMAI_WHISPER_ENGINE_DIR` and set `REMAI_ANDROID_WHISPER_MODEL` to the original multilingual `ggml-small.bin`. The default `REMAI_ANDROID_WHISPER_SHA256` pins the tested source model. Update that hash deliberately when changing the release model.

Build the `remclaude_gui_android_make_apk` target. CMake builds the host quantizer from the same whisper.cpp checkout as the Android client, verifies the original model, and generates a Q5_0 model. Subsequent builds reuse that asset until the source model, quantizer, or build recipe changes. The generated model lives under the Android build directory and is packaged as the uncompressed `assets/remai-whisper.bin` entry. Sign the APK with the usual Remai signing procedure.

Bundled builds read the model directly from the APK. The model chooser and external model directory are used only by development builds. To verify a release, inspect the APK for one uncompressed model entry, install it as an upgrade, and dictate a prompt with the bundled model. The timing log includes the filename used for transcription.
