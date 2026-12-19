# libSceSaveData.native

## add Functional

- [sceSaveDataDirNameSearch, sceSaveDataDirNameSearch2, sceSaveDataConvert, sceSaveDataGetParam, sceSaveDataSetParam, sceSaveDataGetSaveDataMemory, sceSaveDataGetSaveDataMemory2](../../../core/libs/prx/libSceSaveData.native/Export.cpp) (libSceSaveData.native) - a host status, listing or `.param` read error other than a missing path leaves the export as a `filesystem_error` instead of an error code, because search, convert and the param calls run these checks outside any catch. The error code the console returns there is not measured. Closes when: measured on a PS5
