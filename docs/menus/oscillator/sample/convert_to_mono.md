Converts a stereo sample to mono and switches everything in the song that played it to the mono version, keeping its
markers. The mono copy goes in a new file next to the original, as `<NAME>_MONO.WAV`
(<string-for name="STRING_FOR_NEW_FILE">New file</string-for>, which keeps the original), or takes the original's place
under its name (<string-for name="STRING_FOR_REPLACE_ORIGINAL">Replace file</string-for>, after a second
confirmation): every song, kit and preset using the file then gets the mono version, and the stereo original is gone.

Choose how the two channels become one: <string-for name="STRING_FOR_AUTO">AUTO</string-for> (the left channel if the
right one is near silent, the right one if the left one is: about 36 dB quieter or more over the whole sample; otherwise
a mix, which keeps a quiet part such as a room mic at the cost of about 6 dB of level),
<string-for name="STRING_FOR_MIX_LEFT_AND_RIGHT">MIX L+R</string-for>,
<string-for name="STRING_FOR_LEFT_CHANNEL">LEFT</string-for> or
<string-for name="STRING_FOR_RIGHT_CHANNEL">RIGHT</string-for>, then confirm. In the oscillator menu it converts the
sample of one zone: on a multisample oscillator, pick the zone first. Refused while playback runs or anything records.

It's the oscillator menu's last item, after END, and the last on a variant slot's page, after VOL, so no other item
moves while it's there. It's only there while a sample is stereo: once that's converted it goes, and on a horizontal
menu page the item before it is highlighted (in a list, the list goes back to its first item).
