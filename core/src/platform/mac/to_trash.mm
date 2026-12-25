// to_trash.mm — the one interface of macOS to the trash is Objective-C.
#include "platform/to_trash.hpp"

#import <Foundation/Foundation.h>

namespace wtng::platform {

Trashed to_trash(const std::filesystem::path& path) {
    @autoreleasepool {
        NSURL* const url = [NSURL fileURLWithFileSystemRepresentation:path.c_str() isDirectory:NO relativeToURL:nil];
        NSURL* now = nil;
        NSError* error = nil;
        if ([[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:&now error:&error]) {
            return {true, {}, now ? std::filesystem::path(now.fileSystemRepresentation) : std::filesystem::path()};
        }
        const char* const why = error.localizedDescription.UTF8String;
        return {false, why ? why : "macOS refused", {}};
    }
}

} // namespace wtng::platform
