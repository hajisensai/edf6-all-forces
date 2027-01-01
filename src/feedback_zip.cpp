// 日志包里一份内容的压缩（feedback_core.h Packed）：miniz 的原始 deflate 和 CRC-32（third_party/miniz）。
#include "feedback_zip.h"
#include "miniz.h"

namespace crew::feedback {
Packed Deflate(std::string_view s) {
    Packed p;
    p.crc=static_cast<std::uint32_t>(mz_crc32(MZ_CRC32_INIT,reinterpret_cast<const unsigned char*>(s.data()),s.size()));
    std::size_t n=0;
    void* out=s.empty() ? nullptr : tdefl_compress_mem_to_heap(s.data(),s.size(),&n,static_cast<int>(TDEFL_DEFAULT_MAX_PROBES));
    if(out && n<s.size()){p.data.assign(static_cast<const char*>(out),n);p.deflated=true;}
    else p.data.assign(s);
    mz_free(out);
    return p;
}
}  // namespace crew::feedback
