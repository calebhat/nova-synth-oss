/* Copyright 2013-2019 Matt Tytel
 *
 * vital is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * vital is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with vital.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include "JuceHeader.h"

#include "synth_section.h"
#include "bank_exporter.h"
#include "linux_window_helper.h"
#include "synth_preset_selector.h"

class BankExporter;
class LogoButton;
class TabSelector;
class ViewModePill;
class Oscilloscope;
class Spectrogram;
class PresetBrowser;
class VolumeSection;

class LogoSection : public SynthSection {
  public:
    static constexpr float kLogoPaddingY = 2.0f;

    class Listener {
      public:
        virtual ~Listener() { }

        virtual void showAboutSection() = 0;
    };

    LogoSection();

    void resized() override;
    void paintBackground(Graphics& g) override;
    void buttonClicked(Button* clicked_button) override;
    void mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void addListener(Listener* listener) { listeners_.push_back(listener); }
    void setSignalMode(int mode);
    bool isWindowDragActive() const { return drag_state_.active; }
    void pollWindowDrag() {
      if (drag_state_.active) {
        nova_x11::continueWindowDrag(this, drag_state_);
        if (drag_state_.moved)
          dragged_ = true;
      }
    }

  private:
    std::vector<Listener*> listeners_;
    std::unique_ptr<LogoButton> logo_button_;
    nova_x11::DragState drag_state_;
    bool dragged_ = false;
};

class HeaderSection : public SynthSection, public SaveSection::Listener,
                      public SynthPresetSelector::Listener, public LogoSection::Listener,
                      public Timer {
  public:
    class Listener {
      public:
        virtual ~Listener() { }

        virtual void showAboutSection() = 0;
        virtual void deleteRequested(File preset) = 0;
        virtual void tabSelected(int index) = 0;
        virtual void clearTemporaryTab(int current_tab) = 0;
        virtual void setPresetBrowserVisibility(bool visible, int current_tab) = 0;
        virtual void setBankExporterVisibility(bool visible, int current_tab) = 0;
        virtual void bankImported() = 0;
        // NOVA 2.0: Perform (1) / Design (0) header toggle. Default no-op for other listeners.
        virtual void viewModeSelected(int mode) { }
    };

    HeaderSection();
    ~HeaderSection() override;

    void timerCallback() override;
    void paintBackground(Graphics& g) override;
    void resized() override;
    void reset() override;
    void setAllValues(vital::control_map& controls) override;
    void buttonClicked(Button* clicked_button) override;
    void sliderValueChanged(Slider* slider) override;
    void mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void notifyWindowDragStateChanged();

    void setPresetBrowserVisibility(bool visible) override;
    void setBankExporterVisibility(bool visible) override;
    void deleteRequested(File preset) override;
    void bankImported() override;
    void save(File preset) override;

    void setTemporaryTab(String name);

    void showAboutSection() override {
      for (Listener* listener : listeners_)
        listener->showAboutSection();
    }

    void setOscilloscopeMemory(const vital::poly_float* memory);
    void setAudioMemory(const vital::StereoMemory* memory);

    void notifyChange();
    void notifyFresh();
  
    void setSaveSection(SaveSection* save_section) { 
      synth_preset_selector_->setSaveSection(save_section);
      save_section->addSaveListener(this);
    }

    void setBrowser(PresetBrowser* browser) { synth_preset_selector_->setBrowser(browser); }
    void setBankExporter(BankExporter* exporter) { synth_preset_selector_->setBankExporter(exporter); }
    void addListener(Listener* listener) { listeners_.push_back(listener); }
    void setTabOffset(int offset) { tab_offset_ = offset; repaint(); }
    int getCurrentTab() const;
    void updateKeyBadge();
    void updateModeBadge(int mode);

    // Unified 5-tab navigation: mode 1 = Play (Tab 0), mode 0 = Design (Tabs 1..4).
    void setViewMode(int mode);
    int getViewMode() const { return view_mode_; }
    void selectTab(int index);
    TabSelector* getTabSelector() const { return tab_selector_.get(); }
    void setTabModBadge(int tab, int count, Colour accent);
    void clearTabModBadges();

  private:
    void updateTrackPill();
    void updateSaveToast();
    Rectangle<int> getTrackPillBounds() const { return track_pill_bounds_; }

    std::vector<Listener*> listeners_;

    std::unique_ptr<LogoSection> logo_section_;
    std::unique_ptr<TabSelector> tab_selector_;
    std::unique_ptr<OpenGlToggleButton> key_badge_btn_;
    std::unique_ptr<OpenGlShapeButton> close_window_btn_;
    std::unique_ptr<OpenGlQuad> save_toast_bg_;
    std::unique_ptr<PlainTextComponent> save_toast_text_;
    nova_x11::DragState drag_state_;
    int tab_offset_;
    int current_key_root_;
    int current_key_scale_;
    int last_detected_mode_;
    int view_mode_ = 0;
    String track_name_;
    String track_color_;
    Rectangle<int> track_pill_bounds_;
    bool toast_showing_ = false;
    std::unique_ptr<PlainTextComponent> temporary_tab_;
    std::unique_ptr<OpenGlShapeButton> exit_temporary_button_;

    std::unique_ptr<SynthButton> view_spectrogram_;
    std::unique_ptr<Oscilloscope> oscilloscope_;
    std::unique_ptr<Spectrogram> spectrogram_;
    std::unique_ptr<SynthPresetSelector> synth_preset_selector_;
    std::unique_ptr<VolumeSection> volume_section_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HeaderSection)
};

