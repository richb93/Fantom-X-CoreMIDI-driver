#include <unistd.h>
#import <Cocoa/Cocoa.h>

static BOOL removeBundle(NSString *path, NSString *identifier, NSError **error) {
    NSFileManager *manager = NSFileManager.defaultManager;
    if (![manager fileExistsAtPath:path]) return YES;
    NSString *info = [path stringByAppendingPathComponent:@"Contents/Info.plist"];
    NSDictionary *metadata = [NSDictionary dictionaryWithContentsOfFile:info];
    if (![metadata[@"CFBundleIdentifier"] isEqual:identifier] ||
        ![path.stringByResolvingSymlinksInPath isEqual:path.stringByStandardizingPath]) {
        *error = [NSError errorWithDomain:@"FantomX" code:1 userInfo:@{
            NSLocalizedDescriptionKey: [@"Unexpected bundle or symbolic link at " stringByAppendingString:path]
        }];
        return NO;
    }
    return [manager trashItemAtURL:[NSURL fileURLWithPath:path] resultingItemURL:nil error:error];
}

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp activateIgnoringOtherApps:YES];
        NSString *home = NSHomeDirectory();
        NSString *driver = [home stringByAppendingPathComponent:@"Library/Audio/MIDI Drivers/Fantom-X.plugin"];
        NSString *folder = [home stringByAppendingPathComponent:@"Applications/Fantom-X"];
        NSString *app = [folder stringByAppendingPathComponent:@"Uninstall Fantom-X CoreMIDI Driver.app"];
        NSAlert *confirm = [NSAlert new];
        confirm.messageText = @"Remove the Fantom-X CoreMIDI Driver?";
        confirm.informativeText = @"Quit your MIDI apps first. This moves the driver and its uninstaller to the Trash for your account.";
        [confirm addButtonWithTitle:@"Cancel"];
        [confirm addButtonWithTitle:@"Move to Trash"];
        if ([confirm runModal] != NSAlertSecondButtonReturn) return 0;
        NSError *error = nil;
        if (!removeBundle(driver, @"org.fantomx.usbmidi.driver", &error) ||
            !removeBundle(app, @"org.fantomx.usbmidi.uninstall", &error)) {
            [[NSAlert alertWithError:error] runModal];
            return 1;
        }
        rmdir(folder.fileSystemRepresentation);
        NSAlert *done = [NSAlert new];
        done.messageText = @"Fantom-X CoreMIDI Driver removed";
        done.informativeText = @"Log out and back in to finish unloading the driver.";
        [done runModal];
    }
    return 0;
}
