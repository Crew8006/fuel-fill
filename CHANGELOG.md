# Fill To The Flag — update notes

10 December 2026

## What it does
- At each pit stop it tops your fuel up for the rest of the race.
- It measures how much fuel your last laps used (laps with a pit stop are skipped) and averages the last three clean laps.
- Needed fuel = (laps left + margin) x kg per lap. It adds the difference and never takes fuel out.
- Your starting fuel is still whatever you chose in the game's own setup screen.

## Fixed in this build
- No source change. Rebuilt and checked against the current Swofty SDK headers.

## Known limits
- Your car only. AI cars are not touched.
- Races and sprints only. Practice and qualifying pit stops are ignored.
- It needs the race length in laps, so turn the game's UDP telemetry output on. In a timed race it does nothing.
- The pit stop takes no longer. The fuel changes instantly while you are in the box.
