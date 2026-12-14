# libc

## add Functional

- [struct tm](../../../core/libs/prx/libc/src/Time.cpp) (libc) - every export that takes a caller's `struct tm` (`gmtime_s`, `localtime_s`, `gmtime_r`, `localtime_r`, `mktime`, `timegm`, `strptime`, `strftime`, `wcsftime`) reads and writes only its first 36 bytes, the nine `int` calendar fields. GTA V (PPSA04263) keeps a `gmtime_s` result 36 bytes below another stack slot in four functions, and the `_Ttotm` of firmware 13.42 fills exactly those fields. On a PS4 Pro (firmware 10.71) `mktime`, `gmtime_s` and `localtime_s` leave every byte from 36 on untouched ([measurement](https://github.com/boykopovar/AnyPS5/pull/10409)); the other exports are not measured. `tm_gmtoff` and `tm_zone` stay internal to the engine.

# libSceNKWebKit

## change [WTF local time]

- [WTF local time](../../../core/libs/prx/libSceNKWebKit/src/WtfTime.cpp) (libSceNKWebKit) - `calculateLocalTimeOffset` and `GregorianDateTime::setToCurrentLocalTime` call guest libc `time` and `mktime` and the engine's full `localtime_r` conversion, as the `HAVE(TM_GMTOFF)` paths of the PS5 11.x [DateMath.cpp](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WTF/wtf/DateMath.cpp#L232-L387) and [GregorianDateTime.cpp](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WTF/wtf/GregorianDateTime.cpp#L62-L115) call libc, so they follow the `TZ` in the guest environment. Without one the guest libc reads the host zone, not the console time zone setting. The UTC offset for local input keeps the 1 January 2019 `mktime` branch, not the `HAVE(TIMEGM)` one. A failed `localtime_r` or `mktime` throws where WebKit reads an unset `tm`. Closes when: measured in a title process.
