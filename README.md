# Fill To The Flag

A Swofty addon for F1 25 (`crew8006.fuel-fill`).

At each pit stop in a race it tops up your fuel for the rest of the race, based on how much fuel your last clean laps used, plus a safety margin. It never takes fuel out, and it only changes your car.

## Files

- `fuel_fill.cpp` — the addon source.
- `CHANGELOG.md` — update notes and known limits.

## Build

Needs the Swofty SDK headers in `native\include`. From the addon folder:

```
cl /nologo /LD /O2 /EHsc /std:c++latest /Zc:preprocessor /I"native\include" /Fe:"native\fuel_fill.dll" "fuel_fill.cpp"
```

## Licence

All rights reserved. Copyright (c) 2026 Crew8006.
