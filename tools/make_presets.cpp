// make_presets - writes the factory presets (core/include/sb/presets.h) as .vstpreset files.
// usage: make_presets OUT_DIR
#include <cstdio>
#include <string>

#include "../plugin/source/ids.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/vstpresetfile.h"
#include "sb/presets.h"
#include "sb/state.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: make_presets OUT_DIR"); return 2; }
    const std::string dir = argv[1];
    for (int i = 0; i < sb::kNumPresets; ++i) {
        const auto& pr = sb::kPresets[i];
        sb::ParamSet s;  // neutral defaults, then the preset's values
        for (int k = 0; k < pr.count; ++k) s.v[pr.values[k].id] = pr.values[k].value;
        const auto bytes = sb::saveState(s);
        IPtr<MemoryStream> comp = owned(new MemoryStream);
        int32 written = 0;
        comp->write(const_cast<uint8_t*>(bytes.data()), int32(bytes.size()), &written);
        int64 pos;
        comp->seek(0, IBStream::kIBSeekSet, &pos);
        IPtr<MemoryStream> file = owned(new MemoryStream);
        if (!PresetFile::savePreset(file, SignalBuckle::kProcessorUID, comp)) { std::fprintf(stderr, "savePreset failed\n"); return 1; }
        const std::string path = dir + "/" + pr.file + ".vstpreset";
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); return 1; }
        std::fwrite(file->getData(), 1, size_t(file->getSize()), f);
        std::fclose(f);
        std::printf("%s\n", path.c_str());
    }
    return 0;
}
