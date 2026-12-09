// Windows RPC defines this macro before clients include Builder headers.
// Simulate it on other hosts so the public include contract remains testable.
#if defined(_WIN32)
#include <windows.h>
#else
#define interface struct
#endif
#include <iiSDKBuilder/Hls.h>

#ifndef interface
#error "Including Hls.h must preserve the caller's RPC interface macro"
#endif

// The macro must still expand to a usable declaration, not merely remain
// defined after the header restores the caller's preprocessor state.
interface RestoredRpcDeclaration final { int value; };
static_assert(sizeof(RestoredRpcDeclaration) == sizeof(int));

int main() {
    using namespace ii::builder;
    HlsRequest request;
    HlsReport report;
    hls_interface(request) = HlsInterface::combinational;
    hls_interface(report) = hls_interface(request);
    const auto &view = report;
    return hls_interface(view) == HlsInterface::combinational ? 0 : 1;
}
