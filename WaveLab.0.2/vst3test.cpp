/* Minimal VST3 host: load the built bundle, run ModuleEntry, ask the factory
   what it declares. Proves the artefact is loadable and self-describing --
   the VST3 counterpart to claptest.c.

   The VST3 headers come from the SDK that the CMake build already downloaded,
   so build this AFTER cmake --build:

     g++ -O1 -std=c++17 -I build/cpm/vst3sdk vst3test.cpp -o vst3test -ldl
     ./vst3test "build/assets/On The Road Wave Lab 0.1.vst3/Contents/x86_64-linux/On The Road Wave Lab 0.1.so"

   Steinberg also ship a full validator in the SDK
   (public.sdk/samples/vst-hosting/validator); this is the ten-second version
   that needs no second CMake project. */
#include <dlfcn.h>
#include <cstdio>
#include <cstring>
#include <pluginterfaces/base/ipluginbase.h>
#include <pluginterfaces/vst/ivstaudioprocessor.h>

using namespace Steinberg;

int main(int argc, char** argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s <path.so>\n", argv[0]); return 1; }
    void* h = dlopen(argv[1], RTLD_NOW);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }

    auto entry = (bool(*)(void*))dlsym(h, "ModuleEntry");
    auto getf  = (IPluginFactory*(*)())dlsym(h, "GetPluginFactory");
    if (!entry || !getf) { fprintf(stderr, "missing VST3 entry points\n"); return 1; }
    if (!entry(h)) { fprintf(stderr, "ModuleEntry failed\n"); return 1; }

    IPluginFactory* f = getf();
    if (!f) { fprintf(stderr, "GetPluginFactory returned null\n"); return 1; }

    PFactoryInfo fi; f->getFactoryInfo(&fi);
    printf("factory vendor : %s\n", fi.vendor);
    printf("factory url    : %s\n", fi.url);
    int n = f->countClasses();
    printf("classes        : %d\n", n);

    int audio = 0;
    for (int i = 0; i < n; i++) {
        PClassInfo ci; f->getClassInfo(i, &ci);
        printf("  [%d] %-28s category=%s\n", i, ci.name, ci.category);
        if (!strcmp(ci.category, kVstAudioEffectClass)) audio++;
    }
    printf("\n%s\n", audio >= 1 ? "PASS: an audio effect class is declared"
                                : "FAIL: no audio effect class");
    return audio >= 1 ? 0 : 1;
}
