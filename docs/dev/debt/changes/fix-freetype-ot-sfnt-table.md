# libSceFreeTypeOt

## add Pending dependency exports

- [FT_Get_Sfnt_Table](../../../core/libs/prx/libSceFreeTypeOt/CMakeLists.txt) (NID `omDz0x8lyHk`) has an unverified console ABI and behavior. It resolves to the [libSceFreeType adapter](../../../core/libs/prx/libSceFreeType/src/SfntTable.cpp), which returns the native table. The bundled `head` timestamps are unsigned words and `OS/2` includes optical size fields absent from FreeType 2.4.11.
