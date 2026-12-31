#pragma once
#include <stdint.h>

// The vtables of the host's common file dialog objects (filedialog_abi.c).
#ifdef __cplusplus
extern "C" {
#endif
enum {
    FileDialogSlots=27,   // IFileDialog
    ShellItemSlots=8,     // IShellItem
};
extern const void* const guestFileDialogVtable[FileDialogSlots];
extern const void* const guestShellItemVtable[ShellItemSlots];
// A method the host does not implement: logs it, returns E_NOTIMPL.
int32_t fileDialogMissing(const char* object,uint32_t slot);
#ifdef __cplusplus
}
#endif
