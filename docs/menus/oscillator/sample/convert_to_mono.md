Converts a stereo sample to mono: writes a mono copy next to the original file, as `<NAME>_MONO.WAV`, and switches
everything in the song that played the original to the copy, keeping its markers. The original file is kept.

Choose how the two channels become one: <string-for name="STRING_FOR_AUTO">AUTO</string-for> (the left channel if the
right one is near silent, the right one if the left one is, otherwise a mix),
<string-for name="STRING_FOR_MIX_LEFT_AND_RIGHT">MIX L+R</string-for>,
<string-for name="STRING_FOR_LEFT_CHANNEL">LEFT</string-for> or
<string-for name="STRING_FOR_RIGHT_CHANNEL">RIGHT</string-for>, then confirm. In the oscillator menu it converts the
sample of one zone: on a multisample oscillator, pick the zone first. Refused while playback runs or anything records.
