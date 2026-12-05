// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - MinGW cross-build only. JUCE 8 asks for __uuidof (aSmartPointer), which Visual Studio reads as the
// interface it points at; MinGW's __uuidof looks for the smart pointer's own GUID. These give it the interface's.
#include <windows.h>
#include <dxgi.h>
namespace juce { template <class> class ComSmartPtr; }
template <> const GUID& __mingw_uuidof<juce::ComSmartPtr<IDXGIDevice>>()  { return __mingw_uuidof<IDXGIDevice>(); }
template <> const GUID& __mingw_uuidof<juce::ComSmartPtr<IDXGISurface>>() { return __mingw_uuidof<IDXGISurface>(); }
