// au_cocoa_view.m - the Audio Unit's Cocoa view factory.
//
// SPDX-License-Identifier: MIT
//
// AU hosts (Logic, GarageBand, MainStage, Live, ...) open a custom editor by
// asking the AU for kAudioUnitProperty_CocoaUI: a bundle URL and a class name.
// They look the class up in that bundle, check it conforms to AUCocoaUIBase,
// and call -uiViewForAudioUnit:withSize:. The lookup only finds classes that
// are compiled into the bundle's binary, so this one is real Objective-C
// (everything else in the editor uses the runtime from C++).
//
// No SDK headers: the two declarations needed are written out below, and the
// binary links libobjc through desktop/libobjc.tbd. The class exists only in the
// .component binary (build_mac.py), so a host that loads both our AU and our
// VST3 never sees two classes with the same name.

typedef struct objc_class* Class;
typedef struct { double width, height; } TPChorusSize;   // NSSize layout on 64-bit

@interface NSObject { Class isa; }
+ (id)alloc;
- (id)init;
@end

@protocol AUCocoaUIBase
- (unsigned)interfaceVersion;
- (id)uiViewForAudioUnit:(void*)inAudioUnit withSize:(TPChorusSize)inPreferredSize;
@end

// Implemented in au_wrapper.cpp: builds the panel's NSView (autoreleased).
extern void* tp_au_create_view(void* audioUnit, double width, double height);

@interface TPChorusProxiAUViewFactory : NSObject <AUCocoaUIBase>
@end

@implementation TPChorusProxiAUViewFactory
- (unsigned)interfaceVersion { return 0; }
- (id)uiViewForAudioUnit:(void*)inAudioUnit withSize:(TPChorusSize)inPreferredSize
{
    return (id)tp_au_create_view(inAudioUnit, inPreferredSize.width, inPreferredSize.height);
}
@end
