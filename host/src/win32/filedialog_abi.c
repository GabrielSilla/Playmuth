// The vtables of the host's common file dialog (FileDialog.cpp) as Windows
// code sees them: one Windows x64 function per method, forwarding to the
// host's System V implementation. Slots are shobjidl.h's order.
#include <stdint.h>
#include "FileDialogAbi.h"

void hostGateNamed(const char* name);

#define METHOD(name,ret,params,args) \
    ret fd_##name params; \
    static __attribute__((ms_abi)) ret ms_##name params {hostGateNamed(#name);return fd_##name args;}
#define MISSING(object,slot) \
    static __attribute__((ms_abi)) int32_t ms_##object##_##slot(void){hostGateNamed(#object);return fileDialogMissing(#object,slot);}
#define UNKNOWN (const void*)&ms_QueryInterface,(const void*)&ms_AddRef,(const void*)&ms_Release

METHOD(QueryInterface,int32_t,(void* self,const void* id,void** out),(self,id,out))
METHOD(AddRef,uint32_t,(void* self),(self))
METHOD(Release,uint32_t,(void* self),(self))

// IModalWindow, IFileDialog
METHOD(Show,int32_t,(void* self,void* owner),(self,owner))
METHOD(SetFileTypes,int32_t,(void* self,uint32_t count,const void* specs),(self,count,specs))
METHOD(SetFileTypeIndex,int32_t,(void* self,uint32_t index),(self,index))
METHOD(GetFileTypeIndex,int32_t,(void* self,uint32_t* index),(self,index))
MISSING(Dialog,7)    // Advise
MISSING(Dialog,8)    // Unadvise
METHOD(SetOptions,int32_t,(void* self,uint32_t options),(self,options))
METHOD(GetOptions,int32_t,(void* self,uint32_t* options),(self,options))
METHOD(SetDefaultFolder,int32_t,(void* self,void* item),(self,item))
METHOD(SetFolder,int32_t,(void* self,void* item),(self,item))
MISSING(Dialog,13)   // GetFolder
MISSING(Dialog,14)   // GetCurrentSelection
METHOD(SetFileName,int32_t,(void* self,const uint16_t* name),(self,name))
METHOD(GetFileName,int32_t,(void* self,uint16_t** name),(self,name))
METHOD(SetTitle,int32_t,(void* self,const uint16_t* title),(self,title))
METHOD(SetOkButtonLabel,int32_t,(void* self,const uint16_t* label),(self,label))
METHOD(SetFileNameLabel,int32_t,(void* self,const uint16_t* label),(self,label))
METHOD(GetResult,int32_t,(void* self,void** item),(self,item))
METHOD(AddPlace,int32_t,(void* self,void* item,uint32_t place),(self,item,place))
METHOD(SetDefaultExtension,int32_t,(void* self,const uint16_t* extension),(self,extension))
METHOD(Close,int32_t,(void* self,int32_t result),(self,result))
METHOD(SetClientGuid,int32_t,(void* self,const void* guid),(self,guid))
METHOD(ClearClientData,int32_t,(void* self),(self))
MISSING(Dialog,26)   // SetFilter
const void* const guestFileDialogVtable[FileDialogSlots]={
    UNKNOWN,(const void*)&ms_Show,(const void*)&ms_SetFileTypes,(const void*)&ms_SetFileTypeIndex,(const void*)&ms_GetFileTypeIndex,
    (const void*)&ms_Dialog_7,(const void*)&ms_Dialog_8,(const void*)&ms_SetOptions,(const void*)&ms_GetOptions,
    (const void*)&ms_SetDefaultFolder,(const void*)&ms_SetFolder,(const void*)&ms_Dialog_13,(const void*)&ms_Dialog_14,
    (const void*)&ms_SetFileName,(const void*)&ms_GetFileName,(const void*)&ms_SetTitle,(const void*)&ms_SetOkButtonLabel,
    (const void*)&ms_SetFileNameLabel,(const void*)&ms_GetResult,(const void*)&ms_AddPlace,(const void*)&ms_SetDefaultExtension,
    (const void*)&ms_Close,(const void*)&ms_SetClientGuid,(const void*)&ms_ClearClientData,(const void*)&ms_Dialog_26,
};

// IShellItem
MISSING(Item,3)      // BindToHandler
MISSING(Item,4)      // GetParent
METHOD(GetDisplayName,int32_t,(void* self,uint32_t kind,uint16_t** name),(self,kind,name))
METHOD(GetAttributes,int32_t,(void* self,uint32_t mask,uint32_t* attributes),(self,mask,attributes))
MISSING(Item,7)      // Compare
const void* const guestShellItemVtable[ShellItemSlots]={
    UNKNOWN,(const void*)&ms_Item_3,(const void*)&ms_Item_4,(const void*)&ms_GetDisplayName,(const void*)&ms_GetAttributes,(const void*)&ms_Item_7,
};
