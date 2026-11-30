module NeonAscendancy.Core

// S7: plugin-side NPC spawner RTTI bindings (NeonAscendancy.dll).
//
// Declared in module NeonAscendancy.Core because a `native func` resolves to the
// fully-qualified RTTI global of its declaring module, and the plugin registers
// these as "NeonAscendancy.Core.*" (like the rest of NativeBridge.reds). The
// garrison uses NcSpawnCharacter as its default spawner; the stub stress test
// uses the same four calls.
public native func NcSpawnCharacter(recordId: String, x: Float, y: Float, z: Float, yaw: Float) -> EntityID;

public native func NcDespawnCharacter(entityId: EntityID) -> Bool;

public native func NcForgetAllCharacters() -> Int32;

public native func NcSpawnedCharacterCount() -> Int32;

public native func NcSpawnCharacterFailureCount() -> Int32;

