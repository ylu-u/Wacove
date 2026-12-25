#pragma once

#include <windows.h>
#include <objidl.h>
#include <shellapi.h>

#include <functional>
#include <string>

namespace yland::DropIngestor {

bool IsDrawerImageExt(const std::wstring& extLower);
bool HasDroppableFormat(IDataObject* dataObj);
int IngestHDrop(HDROP hDrop, const std::wstring& drawerDir);
int IngestDataObject(
    IDataObject* dataObj,
    const std::wstring& drawerDir,
    std::function<void(int addedCount)> onAsyncAdded = {}
);

} // namespace yland::DropIngestor
