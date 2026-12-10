#pragma once

// Stands in for the firmware's storage_manager.h, which needs FatFs and the generated firmware_version.h. Headers the
// unit tests include (modulation/arpeggiator.h) only name these types.
class Deserializer;
class Serializer;
class Song;
