#include "io/PngWriter.h"

#include "core/Deflate.h"

#include <array>
#include <fstream>

namespace sx {

// Shaderixel's portable zlib. Explicit PNG chunks avoid relying on file extensions or an importer's default transfer.
void WritePng(const std::filesystem::path& file, std::vector<u8>& bytes, int w, int h, int channels, int bits, bool color) {
    std::ofstream out;
    out.exceptions(std::ios::failbit|std::ios::badbit);
    out.open(file,std::ios::binary);
    out.write("\x89PNG\r\n\x1a\n",8);
    auto word=[&](u32 value) {
        for (int shift=24;shift>=0;shift-=8) out.put(char(value>>shift));
    };
    auto chunk=[&](const char* id,const std::vector<u8>& data) {
        static constexpr auto table=[] {
            std::array<u32,256> entries{};
            for (u32 i=0;i<256;++i) {
                u32 v=i;
                for (int j=0;j<8;++j) v=(v>>1)^((v&1)?0xedb88320u:0);
                entries[i]=v;
            }
            return entries;
        }();
        u32 crc=~0u;
        auto write=[&](const char* p,size_t size) {
            if (size) out.write(p,size);
            for (size_t i=0;i<size;++i) crc=table[(crc^u8(p[i]))&255]^(crc>>8);
        };
        word(u32(data.size()));
        write(id,4);
        write(reinterpret_cast<const char*>(data.data()),data.size());
        word(~crc);
    };
    auto side=[](int n,int shift) { return u8(n>>shift); };
    chunk("IHDR",{side(w,24),side(w,16),side(w,8),side(w,0),side(h,24),side(h,16),side(h,8),side(h,0),
                  u8(bits),u8(channels==1?0:channels==3?2:6),0,0,0});
    if (color) chunk("sRGB",{0});
    else chunk("gAMA",{0,1,134,160}); // 100000 = linear
    const size_t pixel=size_t(channels)*bits/8, row=size_t(w)*pixel;
    for (int y=0;y<h;++y) {
        u8* p=bytes.data()+size_t(y)*(row+1);
        p[0]=1; // Sub, performed backwards in place.
        for (size_t x=row;x>pixel;--x) p[x]-=p[x-pixel];
    }
    chunk("IDAT",deflate::ZlibCompress(bytes.data(),bytes.size(),1));
    chunk("IEND",{});
    out.close();
}

}  // namespace sx
