# libSceNKWebKit

## add Functional

- On arm64 an [export](../../../core/libs/prx/libSceNKWebKit/src/Media.cpp) (libSceNKWebKit) that returns a class through a hidden result pointer, such as `WTF::abs(MediaTime)`, `parseDoViCodecParameters`, `parseHEVCCodecParameters` or `ExceptionData::isolatedCopy`, takes that pointer in x8, while the console passes it as the first argument and gets it back in rax. The translator's host bridge passes guest arguments by position and sets no x8, so a translated game calling such an export hands it the wrong arguments. The tests of these four pass the pointer in x8 on arm64 and so do not cover the bridge. The same holds for about 1,500 exports in 27 libraries. Closes when: the bridge passes hidden result pointers and a translated test calls through it.
