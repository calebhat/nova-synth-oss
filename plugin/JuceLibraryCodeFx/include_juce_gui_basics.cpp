/*

    IMPORTANT! This file is auto-generated each time you save your
    project - if you alter its contents, your changes may be overwritten!

*/

#include "AppConfig.h"
#include <juce_gui_basics/juce_gui_basics.cpp>

#if JUCE_LINUX
extern "C" void* nova_get_juce_x11_display() {
  auto* xws = juce::XWindowSystem::getInstanceWithoutCreating();
  return xws ? static_cast<void*>(xws->getDisplay()) : nullptr;
}
#endif
