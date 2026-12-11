module NeonAscendancy.Api1


// Marker for public add-on API level 1 (docs/api-v1.md).
//
// Add-ons guard their calls with @if(ModuleExists("NeonAscendancy.Api1")).
// Redscript sees module names alone at compile time, so this module must keep
// existing in every later release. The other Api/ files share it.
