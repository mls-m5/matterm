#pragma once

// What the C++ side asks of MattermActivity (android/java/.../MattermActivity.java). Nothing
// happens on other systems.

#include <string>

namespace android {

// The system's file picker: SEND opens a document, SAVE creates one named `name`. The answer comes
// back through MattermActivity.nativeDocument (app/mobile/filetransfers.cpp).
constexpr int kDocumentSend = 1, kDocumentSave = 2;
void pickDocument(int purpose, const std::string &name);

// The notification that keeps the app going in the background (ConnectionService); an empty
// title removes it.
void connection(const std::string &title, const std::string &text);

// While a scroll record is made: Android's own finger events go into it too (MattermSurface).
void recordTouches(bool on);

} // namespace android
