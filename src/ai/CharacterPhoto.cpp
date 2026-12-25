#include "ai/CharacterPhoto.h"
#include "ai/CharacterSkin.h"
#include "ai/Comfy.h"
#include "ai/ModelHub.h"
#include <stb_image.h>
#include <stb_image_write.h>
#include <array>
#include <charconv>
#include <fstream>
#include <stdexcept>

namespace sx::character {
namespace {
using Bytes = std::vector<u8>;
Bytes Read(const std::string& file) {
    std::ifstream input(Utf8Path(file), std::ios::binary | std::ios::ate);
    auto n = input.tellg();
    if (n<=0 || n>320*1024*1024) throw std::runtime_error("Missing or oversized UV PNG");
    Bytes data(static_cast<size_t>(n));
    if (!input.seekg(0).read(reinterpret_cast<char*>(data.data()),n))
        throw std::runtime_error("Cannot read UV PNG");
    return data;
}

Bytes Decode(const Bytes& data, int& size, int channels) {
    int w=0,h=0,c=0;
    if (data.size()<26 || data.size()>320*1024*1024 || data[0]!=137 || data[1]!='P' || data[2]!='N'
        || data[3]!='G' || data[24]!=8 || !stbi_info_from_memory(data.data(),int(data.size()),&w,&h,&c)
        || w!=h || w<64 || w>8192 || w%8 || (size && w!=size) || (channels==3 && c<3))
        throw std::runtime_error("Expected matching square 8-bit UV PNGs, 64..8192, divisible by eight");
    size = w;
    std::unique_ptr<u8, decltype(&stbi_image_free)> raw(
        stbi_load_from_memory(data.data(),int(data.size()),&w,&h,&c,channels), stbi_image_free);
    if (!raw) throw std::runtime_error("Invalid UV PNG");
    return {raw.get(),raw.get()+size_t(w)*h*channels};
}

// Estimate a smooth illumination field from visible skin only. Clipping the
// gain and discarding flash pixels keeps freckles and small features intact.
// The subsequent image-to-image pass deals with hard edges and missing detail.
void FlattenLight(Photo& photo, const Bytes& visible) {
    constexpr int grid=16;
    struct Cell { float sum=0, weight=0; };
    std::array<Cell,grid*grid> cells{};
    const int n=photo.size;
    double sum=0, weight=0;
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        const int i=y*n+x;
        const u8* rgb=photo.rgb.data()+3*i;
        const float l=(rgb[0]+2.f*rgb[1]+rgb[2])*.25f;
        if (!visible[i] || l<16 || l>232) continue;
        auto& cell=cells[(y*grid/n)*grid+x*grid/n];
        float w=visible[i]/255.f;
        cell.sum+=w*l; cell.weight+=w;
        sum+=w*l; weight+=w;
    }
    if (!weight) return;
    const float target=float(sum/weight);
    std::array<float,grid*grid> field{};
    for (int j=0;j<grid;++j) for (int i=0;i<grid;++i) {
        float total=0, count=0;
        for (int y=std::max(0,j-2);y<=std::min(grid-1,j+2);++y)
            for (int x=std::max(0,i-2);x<=std::min(grid-1,i+2);++x) {
                const auto& cell=cells[y*grid+x];
                total+=cell.sum; count+=cell.weight;
            }
        field[j*grid+i]=count>0?total/count:target;
    }
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        const float a=std::clamp((x+.5f)*grid/n-.5f,0.f,float(grid-1));
        const float b=std::clamp((y+.5f)*grid/n-.5f,0.f,float(grid-1));
        const int i=std::min(int(a),grid-2), j=std::min(int(b),grid-2);
        auto row=[&](int k) { return std::lerp(field[k*grid+i],field[k*grid+i+1],a-i); };
        const float local=std::lerp(row(j),row(j+1),b-j);
        const float gain=std::clamp(std::lerp(1.f,target/local,.72f),.65f,1.55f);
        u8* rgb=photo.rgb.data()+3*(y*n+x);
        float flash=std::max(0.f,float(std::min({rgb[0],rgb[1],rgb[2]}))-std::max(211.f,local+40.f));
        for (int c=0;c<3;++c) rgb[c]=u8(std::clamp((rgb[c]-flash)*gain+.5f,0.f,255.f));
    }
}

void Append(void* context, void* data, int n) {
    auto& out = *static_cast<Bytes*>(context);
    out.insert(out.end(),static_cast<u8*>(data),static_cast<u8*>(data)+n);
}
} // namespace

skin::Image FlattenGrid(const skin::Image& color, const skin::Image& visible) {
    Photo photo;
    photo.size=color.w;
    photo.rgb.resize(color.v.size());
    for (size_t i=0;i<color.v.size();++i) photo.rgb[i]=u8(std::clamp(LinearToSrgb(color.v[i])*255.f+.5f,0.f,255.f));
    Bytes seen(visible.v.size());
    for (size_t i=0;i<seen.size();++i) seen[i]=u8(std::clamp(visible.v[i]*255.f+.5f,0.f,255.f));
    FlattenLight(photo,seen);
    skin::Image out(color.w,color.h,3);
    for (size_t i=0;i<out.v.size();++i) out.v[i]=SrgbToLinear(photo.rgb[i]/255.f);
    return out;
}

Photo Delight(const Json& args, const std::string& service) {
    if (!args["ai"].B(true)) return DelightOffline(args);
    comfy::Job job;
    job.endpoint=args["endpoint"].S(job.endpoint);
    // Keep face images on the local workstation. Only standard Comfy nodes.
    constexpr std::string_view prefix = "http://127.0.0.1:";
    auto port = std::string_view(job.endpoint);
    if (!port.starts_with(prefix)) throw std::runtime_error("Expected http://127.0.0.1:PORT");
    port.remove_prefix(prefix.size());
    unsigned number=0;
    const auto parsed = std::from_chars(port.data(),port.data()+port.size(),number);
    if (parsed.ec!=std::errc{} || parsed.ptr!=port.data()+port.size() || !number || number>65535)
        throw std::runtime_error("Invalid ComfyUI port");
    if (args.Has("checkpoint")==args.Has("modelId"))
        throw std::runtime_error("Specify one installed ComfyUI checkpoint or CyModelHub modelId");
    job.checkpoint=args["checkpoint"].S();
    if (args.Has("modelId")) {
        if (args["modelId"].S().empty()) throw std::runtime_error("Expected a modelId");
        auto model=modelhub::CharacterCheckpoint(service,args["modelId"].S());
        if (!model.ready()) throw std::runtime_error(model.message);
        job.checkpoint=modelhub::Utf8(model.path.filename());
    }
    if (!job.checkpoint.ends_with(".safetensors") || job.checkpoint.find_first_of(":/\\")!=std::string::npos
        || job.checkpoint.find("..")!=std::string::npos)
        throw std::runtime_error("Expected an installed .safetensors checkpoint filename");

    Photo result;
    result.rgb = Decode(Read(args["photo"].S()),result.size,3);
    Bytes visible = Decode(Read(args["visibility"].S()),result.size,1);
    if (*std::max_element(visible.begin(),visible.end())==0)
        throw std::runtime_error("The visibility mask hides the whole face");
    job.width=job.height=result.size;
    job.negative="portrait, perspective, lighting, flash highlights, hard shadows, specular, seams, text, makeup";
    auto pass = [&](const Bytes& pixels, int channels, const char* prompt, float strength) {
        job.prompt=prompt;
        job.inpaint=channels==4;
        job.denoise=strength;
        job.inputPng.clear();
        if (!stbi_write_png_to_func(Append,&job.inputPng,result.size,result.size,channels,pixels.data(),result.size*channels))
            throw std::runtime_error("Cannot encode ComfyUI input");
        Bytes png;
        std::string error;
        if (!comfy::Run(job,png,error)) throw std::runtime_error(error);
        return Decode(png,result.size,3);
    };
    if (*std::min_element(visible.begin(),visible.end())<255) {
        Bytes rgba(visible.size()*4);
        for (size_t i=0;i<visible.size();++i) {
            for (int c=0;c<3;++c) rgba[4*i+c]=result.rgb[3*i+c];
            rgba[4*i+3]=visible[i];
        }
        auto filled=pass(rgba,4,"Seamless canonical face UV texture, complete missing temples, ears and nape with matching skin tone and pores",1.f);
        for (size_t i=0;i<filled.size();++i) {
            int w=visible[i/3];
            result.rgb[i]=u8((w*result.rgb[i]+(255-w)*filled[i]+127)/255);
        }
    }
    FlattenLight(result,visible);
    result.rgb=pass(result.rgb,3,"Intrinsic diffuse skin albedo, neutral illumination, remove cast shadows, flash and directional light, preserve UV layout, freckles and identity",.28f);
    if (args["stylize"].B())
        result.rgb=pass(result.rgb,3,"Stylized cinematic hand painted diffuse skin albedo, clean broad gradients, preserve facial identity, marks and original UV layout",.21f);
    return result;
}
} // namespace sx::character
