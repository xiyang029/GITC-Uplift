#include "../runtime_payload.h"
// Exact-build, process-local shader additions. Unknown keys use the provider's
// original decoder and retain its native failure behavior; a decoded
// program identical to one RTXMFG replaces is swapped for RTXMFG's own shader.
// Install before any context; retain programs and relay until after exact
// context destruction.
#include <map>
#include <atomic>
class ShaderPort {
    using Decode = void (*)(void*,const void*,void*);
    using Resize = void (*)(void*,size_t);
    inline static ShaderPort* instance{};
    uintptr_t base{};
    unsigned char* site{};
    void* relay{};
    LONG original{},replacement{};
    DWORD protection{};
    Decode decode{};
    Resize resize{};
    bool active{};
    std::atomic<unsigned> callers{};
    std::map<std::string,std::vector<unsigned char>> programs;
    std::vector<xess_payload::Replacement> replacements;
    static void read(uintptr_t p,void* out,size_t count) {
        SIZE_T got{};
        if (!p || count>1000000 || !ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),out,count,&got) || got!=count)
            throw std::runtime_error("shader_port_read");
    }
    template<class T> static T get(uintptr_t p) { T out{}; read(p,&out,sizeof(out)); return out; }
    static std::string string(uintptr_t p) {
        const auto n=get<size_t>(p+16),cap=get<size_t>(p+24);
        if (!n || n>128 || cap<n || cap>65536) throw std::runtime_error("shader_port_string");
        std::string out(n,'\0'); read(cap>=16 ? get<uintptr_t>(p) : p,out.data(),n);
        for (auto c:out) if (c<' ' || c>'~') throw std::runtime_error("shader_port_string_ascii");
        return out;
    }
    // A program from the provider's own decoder is replaced only when its decoded bytes are
    // exactly the Intel program the replacement was proven byte-identical against (SHA-256 and size);
    // any other provider build or program keeps Intel's bytes.
    void native(const std::string& key,void* output) {
        const auto o=reinterpret_cast<uintptr_t>(output);
        const auto start=get<uintptr_t>(o),end=get<uintptr_t>(o+8);
        if (!start || end<start || end-start>1000000) throw std::runtime_error("shader_port_decoded_shape");
        std::vector<unsigned char> decoded(end-start);
        if (!decoded.empty()) read(start,decoded.data(),decoded.size());
        const auto hash=xess_payload::Hash(decoded);
        for (const auto& r:replacements) {
            if (r.nativeBytes!=decoded.size() || r.nativeHash!=hash) continue;
            resize(output,r.bytes.size());
            const auto at=get<uintptr_t>(o),stop=get<uintptr_t>(o+8),cap=get<uintptr_t>(o+16);
            if (!at || stop-at!=r.bytes.size() || cap<stop) throw std::runtime_error("shader_port_output_allocation");
            memcpy(reinterpret_cast<void*>(at),r.bytes.data(),r.bytes.size());
            logEvent("shader_replaced","\"key\":\""+key+"\",\"native_sha256\":\""+hash+"\",\"replacement\":\""+
                r.name+"\",\"bytes\":"+std::to_string(r.bytes.size()));
            return;
        }
    }
    static void dispatch(void* store,const void* keyObject,void* output) {
        auto self=instance;
        if (!self) TerminateProcess(GetCurrentProcess(),100);
        struct Call { std::atomic<unsigned>& count; explicit Call(std::atomic<unsigned>& c):count(c){++count;} ~Call(){--count;} } call(self->callers);
        const auto key=string(reinterpret_cast<uintptr_t>(keyObject));
        for(auto c:key) if(c<'0'||c>'9') throw std::runtime_error("shader_port_key");
        auto found=self->programs.find(key);
        if (found==self->programs.end()) {
            try { self->decode(store,keyObject,output); }
            catch(...) {
                logEvent("shader_decode_failure","\"key\":\""+key+"\"");
                throw;
            }
            self->native(key,output);
            return;
        }
        const auto& bytes=found->second;
        self->resize(output,bytes.size());
        auto start=get<uintptr_t>(reinterpret_cast<uintptr_t>(output));
        auto end=get<uintptr_t>(reinterpret_cast<uintptr_t>(output)+8);
        auto cap=get<uintptr_t>(reinterpret_cast<uintptr_t>(output)+16);
        if (!start || end-start!=bytes.size() || cap<end) throw std::runtime_error("shader_port_output_allocation");
        memcpy(reinterpret_cast<void*>(start),bytes.data(),bytes.size());
    }
    void change(LONG from,LONG to) {
        DWORD old{},unused{};
        if (!VirtualProtect(site,5,PAGE_EXECUTE_READWRITE,&old)) throw std::runtime_error("shader_port_protection");
        LONG prior=InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(site+1),to,from);
        bool flushed=FlushInstructionCache(GetCurrentProcess(),site,5)!=FALSE;
        bool restored=VirtualProtect(site,5,old,&unused)!=FALSE;
        MEMORY_BASIC_INFORMATION state{};
        if (prior!=from || !flushed || !restored || old!=protection ||
            VirtualQuery(site,&state,sizeof(state))!=sizeof(state) || state.Protect!=protection || get<LONG>(reinterpret_cast<uintptr_t>(site+1))!=to)
            TerminateProcess(GetCurrentProcess(),101);
    }
public:
    explicit ShaderPort(HMODULE module,HMODULE payload) {
        const auto& layout=xess_layout::Get(module);
        base=reinterpret_cast<uintptr_t>(module); site=reinterpret_cast<unsigned char*>(base+layout.Rva(0x1ad217));
        MEMORY_BASIC_INFORMATION m{};
        original=get<LONG>(reinterpret_cast<uintptr_t>(site+1));
        const unsigned char decodeExpected[]{0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57,0x48,0x81,0xec,0xb0,0,0,0};
        const unsigned char resizeExpected[]{0x40,0x53,0x48,0x83,0xec,0x20,0x4c,0x8b,0x49,0x08};
        if (instance || *site!=0xe8 || reinterpret_cast<uintptr_t>(site+5)+original!=base+layout.Rva(0x11230) ||
            memcmp(reinterpret_cast<void*>(base+layout.Rva(0x19fda0)),decodeExpected,sizeof(decodeExpected)) ||
            memcmp(reinterpret_cast<void*>(base+layout.Rva(0x1a09c0)),resizeExpected,sizeof(resizeExpected)) ||
            VirtualQuery(site,&m,sizeof(m))!=sizeof(m) || m.AllocationBase!=module || m.Type!=MEM_IMAGE || m.Protect!=PAGE_EXECUTE_READ)
            throw std::runtime_error("shader_port_identity");
        protection=m.Protect;
        decode=reinterpret_cast<Decode>(base+layout.Rva(0x19fda0)); resize=reinterpret_cast<Resize>(base+layout.Rva(0x1a09c0));
        // Embedded resources supply the exact same 54 verified byte arrays.
        // No external program directory is consulted by the game build.
        programs=xess_payload::LoadPrograms(payload);
        // Our own splat and U-Net conv shaders replace Intel's (proven byte-identical; always validated).
        replacements=xess_payload::LoadReplacements(payload);
        // Search only free regions within the signed-rel32 range of this call.
        const auto callEnd=reinterpret_cast<uintptr_t>(site+5);
        const uintptr_t low=callEnd>0x7ffe0000 ? callEnd-0x7ffe0000 : 0x10000;
        const uintptr_t high=callEnd+0x7ffe0000;
        for (uintptr_t p=(low+0xffff)&~uintptr_t(0xffff);p<high;) {
            MEMORY_BASIC_INFORMATION region{};
            if (VirtualQuery(reinterpret_cast<void*>(p),&region,sizeof(region))!=sizeof(region)) break;
            auto end=reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize;
            if (region.State==MEM_FREE && end-p>=0x10000) {
                relay=VirtualAlloc(reinterpret_cast<void*>(p),0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
                if (relay) break;
            }
            if (end<=p) break;
            p=(end+0xffff)&~uintptr_t(0xffff);
        }
        if (!relay) throw std::runtime_error("shader_port_relay_allocation");
        unsigned char stub[14]{0xff,0x25,0,0,0,0};
        const auto destination=reinterpret_cast<uintptr_t>(&dispatch); memcpy(stub+6,&destination,8); memcpy(relay,stub,sizeof(stub));
        DWORD prior{};
        if (!VirtualProtect(relay,0x1000,PAGE_EXECUTE_READ,&prior) || !FlushInstructionCache(GetCurrentProcess(),relay,sizeof(stub))) {
            VirtualFree(relay,0,MEM_RELEASE); relay=nullptr; throw std::runtime_error("shader_port_relay_protection");
        }
        const auto distance=reinterpret_cast<intptr_t>(relay)-reinterpret_cast<intptr_t>(site+5);
        if (distance<INT32_MIN || distance>INT32_MAX) {VirtualFree(relay,0,MEM_RELEASE);relay=nullptr;throw std::runtime_error("shader_port_relay_range");}
        replacement=LONG(distance); instance=this; change(original,replacement); active=true;
        logEvent("shader_port_applied","\"programs\":"+std::to_string(programs.size())+",\"replacements\":"+
            std::to_string(replacements.size()));
    }
    ~ShaderPort() {
        if (active) {
            if(callers.load()!=0) TerminateProcess(GetCurrentProcess(),102);
            change(replacement,original); instance=nullptr;
            if(!VirtualFree(relay,0,MEM_RELEASE)) TerminateProcess(GetCurrentProcess(),103);
            logEvent("shader_port_restored");
        }
    }
};
