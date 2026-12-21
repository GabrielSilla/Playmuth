// The vtables of the host's WIC objects (Wic.cpp) as Windows code sees them:
// one Windows x64 function per method, forwarding to the host's System V
// implementation. Compiled for x86_64-pc-freebsd like guest_abi.c. Slots are
// wincodec.h's order; a method the host does not implement returns E_NOTIMPL
// and names itself in the log.
#include <stdint.h>
#include "WicAbi.h"

void hostGateNamed(const char* name);

#define METHOD(name,ret,params,args) \
    ret wic_##name params; \
    static __attribute__((ms_abi)) ret ms_##name params {hostGateNamed(#name);return wic_##name args;}
#define MISSING(object,slot) \
    static __attribute__((ms_abi)) int32_t ms_##object##_##slot(void){hostGateNamed(#object);return wicMissing(#object,slot);}
#define UNKNOWN (const void*)&ms_QueryInterface,(const void*)&ms_AddRef,(const void*)&ms_Release

// IUnknown, shared by every object.
METHOD(QueryInterface,int32_t,(void* self,const void* id,void** out),(self,id,out))
METHOD(AddRef,uint32_t,(void* self),(self))
METHOD(Release,uint32_t,(void* self),(self))

// IWICImagingFactory
METHOD(CreateDecoderFromFilename,int32_t,(void* self,const uint16_t* name,const void* vendor,uint32_t access,uint32_t options,void** decoder),(self,name,vendor,access,options,decoder))
METHOD(CreateDecoderFromStream,int32_t,(void* self,void* stream,const void* vendor,uint32_t options,void** decoder),(self,stream,vendor,options,decoder))
MISSING(Factory,5)    // CreateDecoderFromFileHandle
MISSING(Factory,6)    // CreateComponentInfo
MISSING(Factory,7)    // CreateDecoder
METHOD(CreateEncoder,int32_t,(void* self,const void* container,const void* vendor,void** encoder),(self,container,vendor,encoder))
MISSING(Factory,9)    // CreatePalette
METHOD(CreateFormatConverter,int32_t,(void* self,void** converter),(self,converter))
MISSING(Factory,11)   // CreateBitmapScaler
MISSING(Factory,12)   // CreateBitmapClipper
MISSING(Factory,13)   // CreateBitmapFlipRotator
METHOD(CreateStream,int32_t,(void* self,void** stream),(self,stream))
MISSING(Factory,15)   // CreateColorContext
MISSING(Factory,16)   // CreateColorTransformer
MISSING(Factory,17)   // CreateBitmap
MISSING(Factory,18)   // CreateBitmapFromSource
MISSING(Factory,19)   // CreateBitmapFromSourceRect
METHOD(CreateBitmapFromMemory,int32_t,(void* self,uint32_t width,uint32_t height,const void* format,uint32_t stride,uint32_t size,const uint8_t* pixels,void** bitmap),
       (self,width,height,format,stride,size,pixels,bitmap))
MISSING(Factory,21)   // CreateBitmapFromHBITMAP
MISSING(Factory,22)   // CreateBitmapFromHICON
MISSING(Factory,23)   // CreateComponentEnumerator
MISSING(Factory,24)   // CreateFastMetadataEncoderFromDecoder
MISSING(Factory,25)   // CreateFastMetadataEncoderFromFrameDecode
MISSING(Factory,26)   // CreateQueryWriter
MISSING(Factory,27)   // CreateQueryWriterFromReader
const void* const guestWicFactoryVtable[WicFactorySlots]={
    UNKNOWN,(const void*)&ms_CreateDecoderFromFilename,(const void*)&ms_CreateDecoderFromStream,(const void*)&ms_Factory_5,(const void*)&ms_Factory_6,
    (const void*)&ms_Factory_7,(const void*)&ms_CreateEncoder,(const void*)&ms_Factory_9,(const void*)&ms_CreateFormatConverter,
    (const void*)&ms_Factory_11,(const void*)&ms_Factory_12,(const void*)&ms_Factory_13,(const void*)&ms_CreateStream,
    (const void*)&ms_Factory_15,(const void*)&ms_Factory_16,(const void*)&ms_Factory_17,(const void*)&ms_Factory_18,
    (const void*)&ms_Factory_19,(const void*)&ms_CreateBitmapFromMemory,(const void*)&ms_Factory_21,(const void*)&ms_Factory_22,
    (const void*)&ms_Factory_23,(const void*)&ms_Factory_24,(const void*)&ms_Factory_25,(const void*)&ms_Factory_26,
    (const void*)&ms_Factory_27,
};

// IWICStream (ISequentialStream, IStream, IWICStream) over memory.
METHOD(StreamRead,int32_t,(void* self,void* data,uint32_t size,uint32_t* done),(self,data,size,done))
METHOD(StreamWrite,int32_t,(void* self,const void* data,uint32_t size,uint32_t* done),(self,data,size,done))
METHOD(StreamSeek,int32_t,(void* self,int64_t move,uint32_t origin,uint64_t* position),(self,move,origin,position))
METHOD(StreamSetSize,int32_t,(void* self,uint64_t size),(self,size))
METHOD(StreamCopyTo,int32_t,(void* self,void* to,uint64_t size,uint64_t* read,uint64_t* written),(self,to,size,read,written))
METHOD(StreamCommit,int32_t,(void* self,uint32_t flags),(self,flags))
METHOD(StreamRevert,int32_t,(void* self),(self))
MISSING(Stream,10)    // LockRegion
MISSING(Stream,11)    // UnlockRegion
METHOD(StreamStat,int32_t,(void* self,void* stat,uint32_t flags),(self,stat,flags))
METHOD(StreamClone,int32_t,(void* self,void** clone),(self,clone))
MISSING(Stream,14)    // InitializeFromIStream
METHOD(InitializeFromFilename,int32_t,(void* self,const uint16_t* name,uint32_t access),(self,name,access))
METHOD(InitializeFromMemory,int32_t,(void* self,uint8_t* data,uint32_t size),(self,data,size))
MISSING(Stream,17)    // InitializeFromIStreamRegion
const void* const guestWicStreamVtable[WicStreamSlots]={
    UNKNOWN,(const void*)&ms_StreamRead,(const void*)&ms_StreamWrite,(const void*)&ms_StreamSeek,(const void*)&ms_StreamSetSize,
    (const void*)&ms_StreamCopyTo,(const void*)&ms_StreamCommit,(const void*)&ms_StreamRevert,(const void*)&ms_Stream_10,(const void*)&ms_Stream_11,
    (const void*)&ms_StreamStat,(const void*)&ms_StreamClone,(const void*)&ms_Stream_14,(const void*)&ms_InitializeFromFilename,
    (const void*)&ms_InitializeFromMemory,(const void*)&ms_Stream_17,
};

// IWICBitmapDecoder
METHOD(QueryCapability,int32_t,(void* self,void* stream,uint32_t* capability),(self,stream,capability))
METHOD(DecoderInitialize,int32_t,(void* self,void* stream,uint32_t options),(self,stream,options))
METHOD(GetContainerFormat,int32_t,(void* self,void* format),(self,format))
MISSING(Decoder,6)    // GetDecoderInfo
MISSING(Decoder,7)    // CopyPalette
MISSING(Decoder,8)    // GetMetadataQueryReader
MISSING(Decoder,9)    // GetPreview
METHOD(DecoderGetColorContexts,int32_t,(void* self,uint32_t count,void** contexts,uint32_t* actual),(self,count,contexts,actual))
MISSING(Decoder,11)   // GetThumbnail
METHOD(GetFrameCount,int32_t,(void* self,uint32_t* count),(self,count))
METHOD(GetFrame,int32_t,(void* self,uint32_t index,void** frame),(self,index,frame))
const void* const guestWicDecoderVtable[WicDecoderSlots]={
    UNKNOWN,(const void*)&ms_QueryCapability,(const void*)&ms_DecoderInitialize,(const void*)&ms_GetContainerFormat,
    (const void*)&ms_Decoder_6,(const void*)&ms_Decoder_7,(const void*)&ms_Decoder_8,(const void*)&ms_Decoder_9,
    (const void*)&ms_DecoderGetColorContexts,(const void*)&ms_Decoder_11,(const void*)&ms_GetFrameCount,(const void*)&ms_GetFrame,
};

// IWICBitmapSource, shared by the frame and the converter.
METHOD(GetSize,int32_t,(void* self,uint32_t* width,uint32_t* height),(self,width,height))
METHOD(GetPixelFormat,int32_t,(void* self,void* format),(self,format))
METHOD(GetResolution,int32_t,(void* self,double* x,double* y),(self,x,y))
MISSING(Source,6)     // CopyPalette
METHOD(CopyPixels,int32_t,(void* self,const void* rect,uint32_t stride,uint32_t size,uint8_t* buffer),(self,rect,stride,size,buffer))
#define SOURCE (const void*)&ms_GetSize,(const void*)&ms_GetPixelFormat,(const void*)&ms_GetResolution,(const void*)&ms_Source_6,(const void*)&ms_CopyPixels

// IWICBitmapFrameDecode
MISSING(Frame,8)      // GetMetadataQueryReader
METHOD(FrameGetColorContexts,int32_t,(void* self,uint32_t count,void** contexts,uint32_t* actual),(self,count,contexts,actual))
MISSING(Frame,10)     // GetThumbnail
const void* const guestWicFrameVtable[WicFrameSlots]={
    UNKNOWN,SOURCE,(const void*)&ms_Frame_8,(const void*)&ms_FrameGetColorContexts,(const void*)&ms_Frame_10,
};

// IWICFormatConverter
METHOD(ConverterInitialize,int32_t,(void* self,void* source,const void* format,uint32_t dither,void* palette,double alpha,uint32_t paletteType),
       (self,source,format,dither,palette,alpha,paletteType))
METHOD(CanConvert,int32_t,(void* self,const void* from,const void* to,int32_t* can),(self,from,to,can))
const void* const guestWicConverterVtable[WicConverterSlots]={
    UNKNOWN,SOURCE,(const void*)&ms_ConverterInitialize,(const void*)&ms_CanConvert,
};

// IWICBitmap: a picture from memory (CreateBitmapFromMemory, title 1.59).
MISSING(Bitmap,8)     // Lock
MISSING(Bitmap,9)     // SetPalette
METHOD(BitmapSetResolution,int32_t,(void* self,double x,double y),(self,x,y))
const void* const guestWicBitmapVtable[WicBitmapSlots]={
    UNKNOWN,SOURCE,(const void*)&ms_Bitmap_8,(const void*)&ms_Bitmap_9,(const void*)&ms_BitmapSetResolution,
};

// IWICBitmapEncoder: JPEG, PNG and BMP into a stream (title 1.59: the engine
// encodes a JPEG into CreateStreamOnHGlobal's stream when Forza Horizon 3
// saves a modified car; without it the game waited on "Saving" forever).
METHOD(EncoderInitialize,int32_t,(void* self,void* stream,uint32_t cache),(self,stream,cache))
METHOD(EncoderGetContainerFormat,int32_t,(void* self,void* format),(self,format))
MISSING(Encoder,5)    // GetEncoderInfo
METHOD(EncoderSetColorContexts,int32_t,(void* self,uint32_t count,void** contexts),(self,count,contexts))
MISSING(Encoder,7)    // SetPalette
MISSING(Encoder,8)    // SetThumbnail
MISSING(Encoder,9)    // SetPreview
METHOD(CreateNewFrame,int32_t,(void* self,void** frame,void** options),(self,frame,options))
METHOD(EncoderCommit,int32_t,(void* self),(self))
MISSING(Encoder,12)   // GetMetadataQueryWriter
const void* const guestWicEncoderVtable[WicEncoderSlots]={
    UNKNOWN,(const void*)&ms_EncoderInitialize,(const void*)&ms_EncoderGetContainerFormat,(const void*)&ms_Encoder_5,
    (const void*)&ms_EncoderSetColorContexts,(const void*)&ms_Encoder_7,(const void*)&ms_Encoder_8,(const void*)&ms_Encoder_9,
    (const void*)&ms_CreateNewFrame,(const void*)&ms_EncoderCommit,(const void*)&ms_Encoder_12,
};

// IWICBitmapFrameEncode
METHOD(FrameEncodeInitialize,int32_t,(void* self,void* options),(self,options))
METHOD(FrameSetSize,int32_t,(void* self,uint32_t width,uint32_t height),(self,width,height))
METHOD(FrameSetResolution,int32_t,(void* self,double x,double y),(self,x,y))
METHOD(FrameSetPixelFormat,int32_t,(void* self,void* format),(self,format))
METHOD(FrameSetColorContexts,int32_t,(void* self,uint32_t count,void** contexts),(self,count,contexts))
MISSING(FrameEncode,8)   // SetPalette
MISSING(FrameEncode,9)   // SetThumbnail
METHOD(WritePixels,int32_t,(void* self,uint32_t lines,uint32_t stride,uint32_t size,const uint8_t* pixels),(self,lines,stride,size,pixels))
METHOD(WriteSource,int32_t,(void* self,void* source,const void* rect),(self,source,rect))
METHOD(FrameCommit,int32_t,(void* self),(self))
MISSING(FrameEncode,13)  // GetMetadataQueryWriter
const void* const guestWicFrameEncodeVtable[WicFrameEncodeSlots]={
    UNKNOWN,(const void*)&ms_FrameEncodeInitialize,(const void*)&ms_FrameSetSize,(const void*)&ms_FrameSetResolution,
    (const void*)&ms_FrameSetPixelFormat,(const void*)&ms_FrameSetColorContexts,(const void*)&ms_FrameEncode_8,(const void*)&ms_FrameEncode_9,
    (const void*)&ms_WritePixels,(const void*)&ms_WriteSource,(const void*)&ms_FrameCommit,(const void*)&ms_FrameEncode_13,
};

// IPropertyBag2: the encoder options (ImageQuality).
MISSING(Options,3)    // Read
METHOD(OptionsWrite,int32_t,(void* self,uint32_t count,const void* properties,const void* values),(self,count,properties,values))
METHOD(OptionsCount,int32_t,(void* self,uint32_t* count),(self,count))
MISSING(Options,6)    // GetPropertyInfo
MISSING(Options,7)    // LoadObject
const void* const guestWicOptionsVtable[WicOptionsSlots]={
    UNKNOWN,(const void*)&ms_Options_3,(const void*)&ms_OptionsWrite,(const void*)&ms_OptionsCount,(const void*)&ms_Options_6,(const void*)&ms_Options_7,
};
