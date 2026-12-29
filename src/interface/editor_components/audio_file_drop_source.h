/* Copyright 2013-2019 Matt Tytel
 * Modified for NOVA Synth (GPLv3): Hardened Linux XWayland/Bitwig XDND Drag-and-Drop
 */

#pragma once

#include "JuceHeader.h"

#include <climits>

class AudioFileDropSource : public FileDragAndDropTarget {
  public:
    class Listener {
      public:
        virtual ~Listener() { }
        virtual void audioFileLoaded(const File& file) = 0;
    };

    AudioFileDropSource() {
      format_manager_.registerBasicFormats();
    }

    static String normalizeDroppedPath(const String& raw) {
      String s = raw.trim();
      if (s.startsWithIgnoreCase("file://localhost/"))
        s = s.substring(16);
      else if (s.startsWithIgnoreCase("file://"))
        s = s.substring(7);
      // URL-decode %XX sequences (e.g. %20 for spaces in Bitwig recordings/presets)
      String decoded;
      decoded.preallocateBytes(static_cast<size_t>(s.length()) + 1);
      for (int i = 0; i < s.length(); ++i) {
        juce_wchar c = s[i];
        if (c == '%' && i + 2 < s.length()) {
          String hex = s.substring(i + 1, i + 3);
          int val = hex.getHexValue32();
          if (val > 0 && val <= 255) {
            decoded += static_cast<char>(val);
            i += 2;
            continue;
          }
        }
        decoded += c;
      }
      return decoded.trim();
    }

    static bool isSupportedAudioExtension(const String& path) {
      String lower = path.toLowerCase();
      return lower.endsWith(".wav") || lower.endsWith(".aif") ||
             lower.endsWith(".aiff") || lower.endsWith(".flac") ||
             lower.endsWith(".ogg");
    }

    bool isInterestedInFileDrag(const StringArray& files) override {
      if (files.size() < 1)
        return false;

      String file = normalizeDroppedPath(files[0]);
      if (isSupportedAudioExtension(file))
        return true;

      StringArray wildcards;
      wildcards.addTokens(getExtensions(), ";", "\"");
      for (const String& wildcard : wildcards) {
        if (file.matchesWildcard(wildcard, true))
          return true;
      }
      return false;
    }

    void filesDropped(const StringArray& files, int x, int y) override {
      if (files.size() == 0)
        return;

      String normalized = normalizeDroppedPath(files[0]);
      File file(normalized);
      if (!file.existsAsFile())
        file = File(files[0]);
      if (!file.existsAsFile())
        return;

      audioFileLoaded(file);
      for (Listener* listener : listeners_)
        listener->audioFileLoaded(file);
    }

    virtual void audioFileLoaded(const File& file) = 0;
    void addListener(Listener* listener) { listeners_.push_back(listener); }

    String getExtensions() { return format_manager_.getWildcardForAllFormats(); }

    AudioFormatManager& formatManager() { return format_manager_; }

  protected:
    AudioFormatManager format_manager_;

  private:
    std::vector<Listener*> listeners_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioFileDropSource)
};
