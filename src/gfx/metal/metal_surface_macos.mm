// Backs a host NSView with a CAMetalLayer so MetalDevice::CreateSwapChain
// has a layer to drive. Windowing libraries hand out plain NSViews;
// CAMetalLayer needs a layer-backed one.
//
// Returning a CAMetalLayer* through `void*` keeps the caller (the gfx
// factory glue) free of any Objective-C type knowledge — the swap-chain
// implementation casts back inside its own .mm.

#import <Cocoa/Cocoa.h>
#import <QuartzCore/CAMetalLayer.h>

namespace whiteout::flakes::gfx::metal {

// `handle` is an NSWindow* (GLFW's glfwGetCocoaWindow) or an NSView*
// (winit's AppKit handle, SDL_Metal_CreateView). Both are ObjC
// objects, so asking the class is safe. The layer is owned by the view,
// which the host keeps alive for the window's lifetime — so we don't bump
// retain ourselves.
void* CreateMetalLayerForCocoaHandle(void* handle) {
    id obj = (__bridge id)handle;
    NSView* view = nil;
    if ([obj isKindOfClass:[NSWindow class]])
        view = [(NSWindow*)obj contentView];
    else if ([obj isKindOfClass:[NSView class]])
        view = (NSView*)obj;
    if (!view)
        return nullptr;

    // If a prior call already attached a CAMetalLayer (e.g. CreateSwapChain
    // ran once, was destroyed, and is being re-created on resize), reuse
    // the existing one so we don't strand it.
    if ([[view layer] isKindOfClass:[CAMetalLayer class]])
        return (__bridge void*)[view layer];

    CAMetalLayer* layer = [CAMetalLayer layer];
    [view setWantsLayer:YES];
    [view setLayer:layer];
    return (__bridge void*)layer;
}

} // namespace whiteout::flakes::gfx::metal
