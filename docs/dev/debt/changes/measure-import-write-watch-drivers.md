# libSceAgcDriver

## change [Pages under an import window]

- [Pages under an import window](../../../core/libs/prx/libSceAgcDriver/Execution/src/GuestMemory.cpp) unprotected by an import count as stored only when their bytes change: a same-value CPU store in that window cannot be told from driver activity and does not win over pending results or depth publication.
