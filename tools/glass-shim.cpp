// Temporary compatibility shim: newer cutefish-toolkit removed View::setGlass.
extern "C" void reef_glass_shim(void*) __asm__("_ZN8cutefish2ui4View8setGlassESt6vectorINS0_9ViewGlassESaIS3_EE");
extern "C" void reef_glass_shim(void*) {}
