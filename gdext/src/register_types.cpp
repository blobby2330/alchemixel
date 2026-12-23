#include "cell_layer.h"
#include "gif_recorder.h"
#include "sim_world.h"

#include <gdextension_interface.h>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

using namespace godot;

static void initialize_alchemixel(ModuleInitializationLevel level) {
	if (level != MODULE_INITIALIZATION_LEVEL_SCENE) return;
	GDREGISTER_CLASS(SimWorld);
	GDREGISTER_CLASS(GifRecorder);
	GDREGISTER_CLASS(CellLayer);
}

static void uninitialize_alchemixel(ModuleInitializationLevel level) {
	(void)level;
}

extern "C" {
GDExtensionBool GDE_EXPORT alchemixel_library_init(GDExtensionInterfaceGetProcAddress get_proc_address,
		GDExtensionClassLibraryPtr library, GDExtensionInitialization *r_initialization) {
	GDExtensionBinding::InitObject init(get_proc_address, library, r_initialization);
	init.register_initializer(initialize_alchemixel);
	init.register_terminator(uninitialize_alchemixel);
	init.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);
	return init.init();
}
}
