package dev.aeroclicker.bridge.ornithe.mixin;

import org.spongepowered.asm.mixin.Mixin;
import org.spongepowered.asm.mixin.injection.At;
import org.spongepowered.asm.mixin.injection.Inject;
import org.spongepowered.asm.mixin.injection.callback.CallbackInfo;

import dev.aeroclicker.bridge.ornithe.StateExport;
import net.minecraft.unmapped.C_40996800;
import net.minecraft.unmapped.C_42232651;

/**
 * Reports client-side attacks through the same logic the Forge bridge gets from
 * {@code AttackEntityEvent}. The names are Ornithe intermediary names, so the injection is
 * applied directly at runtime without a refmap.
 */
@Mixin(C_40996800.class)
public abstract class AttackMixin {
    @Inject(method = "m_09197368", at = @At("HEAD"), remap = false)
    private void aeroclicker$onAttack(C_42232651 target, CallbackInfo ci) {
        StateExport.onAttack(this, target);
    }
}
