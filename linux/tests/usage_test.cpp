// The counting behind "is an app using the camera", without a device.
#include "linux/usage.h"

#include <cstdio>

using cameratunnel::UsageCounter;

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

}  // namespace

int main() {
    {
        UsageCounter counter(500);
        Check(!counter.InUse(0) && counter.ChangesInMs(0) == -1, "nothing open: not in use");
        counter.Opened(1000);
        Check(!counter.InUse(1100), "open for 100 ms: not in use yet");
        Check(counter.ChangesInMs(1100) == 400, "and may be in 400 ms");
        counter.Closed(1150);
        Check(!counter.InUse(5000), "only listed: never in use");
    }
    {
        UsageCounter counter(500);
        counter.Opened(0);
        Check(counter.InUse(500) && counter.ChangesInMs(500) == -1, "open for 500 ms: in use");
        counter.Opened(600);
        counter.Closed(650);
        Check(counter.InUse(650), "another app lists cameras meanwhile: still in use");
        counter.Closed(700);
        Check(!counter.InUse(700), "closed: not in use at once");
        counter.Opened(800);
        Check(!counter.InUse(900), "opened again: has to last again");
    }
    {
        UsageCounter counter(500);
        counter.Closed(10);
        counter.Opened(20);
        Check(counter.openers() == 1 && counter.InUse(600),
              "a close that was never counted as an open does not hide the next one");
        counter.Reset();
        Check(!counter.InUse(700), "after lost events: not in use");
    }
    {
        UsageCounter counter(500);
        counter.Opened(0);
        counter.Streaming(0);
        Check(!counter.InUse(5000), "the driver counts: an open device alone is not use");
        counter.Streaming(1);
        Check(counter.InUse(5000), "the driver says an app streams: in use at once");
        counter.Streaming(0);
        Check(!counter.InUse(5000), "and not in use when it stops");
    }
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
