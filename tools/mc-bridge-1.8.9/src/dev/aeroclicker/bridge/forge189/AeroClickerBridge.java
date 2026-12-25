package dev.aeroclicker.bridge.forge189;

import net.minecraftforge.fml.common.Mod;
import net.minecraftforge.fml.common.event.FMLInitializationEvent;

/**
 * Forge 1.8.9 entrypoint for the read-only AeroClicker bridge.
 *
 * <p>Minecraft 1.8.9 runs on Java 8, so this companion is built as Java 8 bytecode. The game
 * classes are reached only through reflection from {@link StateExport}; this class merely
 * exists so FML discovers the mod and starts the exporter thread.</p>
 */
@Mod(
    modid = "aeroclickerbridge",
    name = "AeroClicker Bridge",
    version = "1.0.0",
    acceptedMinecraftVersions = "[1.8.9]",
    clientSideOnly = true,
    useMetadata = false
)
public final class AeroClickerBridge {
    @Mod.EventHandler
    public void init(FMLInitializationEvent event) {
        StateExport.start();
    }
}
