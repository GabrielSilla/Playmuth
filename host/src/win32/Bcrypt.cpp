// BCrypt hashes the engine uses (the game folder check): SHA-256 and SHA-1
// by the host's own implementation. Other algorithms, HMAC secrets and
// providers are a diagnostic stop. Handles live in the host's handle table.
#include "Win32.h"
#include <mutex>
#include <optional>
#include <random>
#include "../Sha256.h"
#include <cstring>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "exports.inc"
#undef EXPORT

using namespace azimuth::win32;

namespace {
constexpr int32_t StatusSuccess=0,StatusInvalidHandle=int32_t(0xc0000008),StatusInvalidParameter=int32_t(0xc000000d);
struct Algorithm:Object {azimuth::Hash::Kind kind;};
// Windows 10 provides predefined algorithm handles without opening a
// provider. They never enter the handle table and cannot be closed.
std::optional<azimuth::Hash::Kind> algorithmKind(void* handle) {
    switch(reinterpret_cast<uintptr_t>(handle)) {
        case 0x31:return azimuth::Hash::Kind::Sha1;
        case 0x41:return azimuth::Hash::Kind::Sha256;
    }
    if(auto provider=findHandleOf<Algorithm>(handle))return provider->kind;
    return std::nullopt;
}
struct HashObject:Object {azimuth::Hash hash;explicit HashObject(azimuth::Hash::Kind kind):hash(kind){}};
[[noreturn]] void unsupported(const std::string& what){stopGuest("bcrypt ainda sem adaptacao para este uso: "+what);}
std::string text(const uint16_t* value){return value?utf8(value,length(value)):std::string("(nulo)");}
}

extern "C" int32_t win_BCryptOpenAlgorithmProvider(void** algorithm,const uint16_t* id,const uint16_t* implementation,uint32_t flags) {
    if(!algorithm||!id)return StatusInvalidParameter;
    auto name=text(id);
    if(implementation||flags)unsupported("BCryptOpenAlgorithmProvider "+name+" com provedor "+text(implementation)+" e flags "+std::to_string(flags));
    auto object=std::make_shared<Algorithm>();
    if(name=="SHA256")object->kind=azimuth::Hash::Kind::Sha256;
    else if(name=="SHA1")object->kind=azimuth::Hash::Kind::Sha1;
    else unsupported("BCryptOpenAlgorithmProvider do algoritmo "+name);
    *algorithm=addHandle(object);
    return StatusSuccess;
}
extern "C" int32_t win_BCryptCloseAlgorithmProvider(void* algorithm,uint32_t) {
    if(!findHandleOf<Algorithm>(algorithm))return StatusInvalidHandle;
    removeHandle(algorithm);return StatusSuccess;
}
// The hash object buffer, when the engine passes one, is left unused: the
// state lives in the host object.
extern "C" int32_t win_BCryptCreateHash(void* algorithm,void** hash,uint8_t*,uint32_t,uint8_t* secret,uint32_t secretSize,uint32_t flags) {
    auto kind=algorithmKind(algorithm);
    if(!kind)return StatusInvalidHandle;
    if(!hash)return StatusInvalidParameter;
    if(secret||secretSize||flags)unsupported("BCryptCreateHash com segredo (HMAC) ou flags "+std::to_string(flags));
    *hash=addHandle(std::make_shared<HashObject>(*kind));
    return StatusSuccess;
}
extern "C" int32_t win_BCryptHashData(void* hash,uint8_t* input,uint32_t size,uint32_t flags) {
    auto h=findHandleOf<HashObject>(hash);
    if(!h)return StatusInvalidHandle;
    if(flags||(size&&!input))return StatusInvalidParameter;
    h->hash.add(input,size);return StatusSuccess;
}
extern "C" int32_t win_BCryptFinishHash(void* hash,uint8_t* output,uint32_t size,uint32_t flags) {
    auto h=findHandleOf<HashObject>(hash);
    if(!h)return StatusInvalidHandle;
    if(flags||!output||size!=h->hash.size())return StatusInvalidParameter;
    auto digest=h->hash.finish();std::memcpy(output,digest.data(),digest.size());
    return StatusSuccess;
}
extern "C" int32_t win_BCryptHash(void* algorithm,uint8_t* secret,uint32_t secretSize,uint8_t* input,uint32_t size,uint8_t* output,uint32_t outputSize) {
    if(secret||secretSize)return StatusInvalidParameter;
    void* hash=nullptr;
    auto result=win_BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0);
    if(result)return result;
    result=win_BCryptHashData(hash,input,size,0);
    if(!result)result=win_BCryptFinishHash(hash,output,outputSize,0);
    win_BCryptDestroyHash(hash);
    return result;
}
extern "C" int32_t win_BCryptDestroyHash(void* hash) {
    if(!findHandleOf<HashObject>(hash))return StatusInvalidHandle;
    removeHandle(hash);return StatusSuccess;
}
// Random bytes from the host's generator, whatever the algorithm handle.
extern "C" int32_t win_BCryptGenRandom(void*,uint8_t* buffer,uint32_t size,uint32_t) {
    if(!buffer&&size)return int32_t(0xC000000D);   // STATUS_INVALID_PARAMETER
    static std::mutex lock;static std::mt19937_64 random{std::random_device{}()};
    std::lock_guard<std::mutex> guard(lock);
    for(uint32_t n=0;n<size;){uint64_t value=random();for(int k=0;k<8&&n<size;++k,++n)buffer[n]=uint8_t(value>>(8*k));}
    return 0;
}
// The two sizes a hash's caller asks for (title 1.55, Forza Horizon 3):
// ObjectLength (the hash object buffer, which the host leaves unused) and
// HashDigestLength. Other properties are a diagnostic stop.
extern "C" int32_t win_BCryptGetProperty(void* object,const uint16_t* property,uint8_t* output,uint32_t size,uint32_t* result,uint32_t flags) {
    if(!property||!result||flags)return StatusInvalidParameter;
    size_t digest;
    if(auto kind=algorithmKind(object))digest=azimuth::Hash(*kind).size();
    else if(auto h=findHandleOf<HashObject>(object))digest=h->hash.size();
    else return StatusInvalidHandle;
    auto name=text(property);
    uint32_t value;
    if(name=="ObjectLength")value=64;
    else if(name=="HashDigestLength")value=uint32_t(digest);
    else unsupported("BCryptGetProperty da propriedade "+name);
    *result=4;
    if(!output)return StatusSuccess;
    if(size<4)return int32_t(0xc0000023);   // STATUS_BUFFER_TOO_SMALL
    std::memcpy(output,&value,4);return StatusSuccess;
}
