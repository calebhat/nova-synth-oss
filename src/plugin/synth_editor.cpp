/* Copyright 2013-2019 Matt Tytel
 *
 * pylon is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * pylon is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with pylon.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "synth_editor.h"

#include "authentication.h"
#include "default_look_and_feel.h"
#include "synth_plugin.h"
#include "load_save.h"
#include "linux_window_helper.h"
#include "nova_transport_toggle.h"

SynthEditor::SynthEditor(SynthPlugin& synth) :
    AudioProcessorEditor(&synth), SynthGuiInterface(&synth), synth_(synth), was_animating_(true),
    last_scale_factor_(0.0f) {
  static constexpr int kHeightBuffer = 50;
  
  setLookAndFeel(DefaultLookAndFeel::instance());

#if !NO_AUTH
  Authentication::create();
#endif
  gui_->enableRedoBackground(false);
  gui_->setOscilloscopeMemory(synth.getOscilloscopeMemory());
  gui_->setAudioMemory(synth.getAudioMemory());
  gui_->animate(LoadSave::shouldAnimateWidgets());

  constrainer_.setMinimumSize(vital::kMinWindowWidth, vital::kMinWindowHeight);
  double ratio = (1.0 * vital::kDefaultWindowWidth) / vital::kDefaultWindowHeight;
  constrainer_.setFixedAspectRatio(ratio);
  constrainer_.setGui(gui_.get());
  setConstrainer(&constrainer_);

  Rectangle<int> total_bounds = Desktop::getInstance().getDisplays().getTotalBounds(true);
  total_bounds.removeFromBottom(kHeightBuffer);

  addAndMakeVisible(gui_.get());
  float window_size = LoadSave::loadWindowSize();
  window_size = std::min(window_size, total_bounds.getWidth() / (1.0f * vital::kDefaultWindowWidth));
  window_size = std::min(window_size, total_bounds.getHeight() / (1.0f * vital::kDefaultWindowHeight));
  int width = std::round(window_size * vital::kDefaultWindowWidth);
  int height = std::round(window_size * vital::kDefaultWindowHeight);
  setResizable(true, true);
  setSize(width, height);
  gui_->reset();
  gui_->enableRedoBackground(true);

  setWantsKeyboardFocus(true);
  addKeyListener(gui_.get());
  addMouseListener(this, true);
}

SynthEditor::~SynthEditor() {
  stopTimer();
  removeMouseListener(this);
}

void SynthEditor::timerCallback() {
  // Intentionally disabled: 100ms X11 polling caused cross-thread Xlib/GLX contention
  // when multiple NOVASynth editors shared one BitwigPluginHost process.
  // Focus is claimed cleanly once on open (parentHierarchyChanged) and on click (mouseDown).
  stopTimer();
}

void SynthEditor::mouseDown(const MouseEvent& e) {
  if (nova_transport::isTextInputComponent(e.eventComponent))
    return;
  const bool modal_active = (gui_ && gui_->hasActivePopupOrModal());
  Component::SafePointer<SynthEditor> self(this);
  Component::SafePointer<Component> clicked(e.eventComponent);
  MessageManager::callAsync([self, clicked, modal_active]() mutable {
    if (!self || !self->gui_)
      return;
    nova_x11::claimFocusFromHostWrapper(self.getComponent());
    Component* focused = Component::getCurrentlyFocusedComponent();
    if (modal_active) {
      // User clicked outside an editable TextEditor while a modal/browser is open:
      // release TextEditor focus so Spacebar toggles Bitwig immediately.
      if (nova_transport::isTextInputComponent(focused)) {
        if (clicked && clicked->getWantsKeyboardFocus())
          clicked->grabKeyboardFocus();
        else
          Component::unfocusAllComponents();
      }
      return;
    }
    if (!nova_transport::isTextInputFocused(nullptr) &&
        !self->gui_->hasActivePopupOrModal() &&
        (focused == nullptr || !self->isParentOf(focused))) {
      self->gui_->grabKeyboardFocus();
    }
  });
}

void SynthEditor::parentHierarchyChanged() {
  AudioProcessorEditor::parentHierarchyChanged();
  Component::SafePointer<FullInterface> safe_gui(gui_.get());
  MessageManager::callAsync([safe_gui]() mutable {
    if (safe_gui && safe_gui->isShowing() && Component::getCurrentlyFocusedComponent() == nullptr)
      safe_gui->grabKeyboardFocus();
  });
}

bool SynthEditor::keyPressed(const KeyPress& key) {
  if (key.getKeyCode() == KeyPress::escapeKey && gui_)
    return gui_->handleEscapeKey();
  if (key.getKeyCode() == KeyPress::spaceKey && gui_)
    return gui_->handleTransportToggleKey(key, Component::getCurrentlyFocusedComponent());
  return false;
}

void SynthEditor::resized() {
  AudioProcessorEditor::resized();
  gui_->setBounds(getLocalBounds());
}

void SynthEditor::setScaleFactor(float newScale) {
  AudioProcessorEditor::setScaleFactor(newScale);
  // Avoid redundant full-canvas software rasterization on initial open when scale did not change.
  if (last_scale_factor_ > 0.0f && std::abs(newScale - last_scale_factor_) < 1e-4f)
    return;
  last_scale_factor_ = newScale;
  gui_->redoBackground();
}

void SynthEditor::updateFullGui() {
  SynthGuiInterface::updateFullGui();
  synth_.updateHostDisplay();
}
