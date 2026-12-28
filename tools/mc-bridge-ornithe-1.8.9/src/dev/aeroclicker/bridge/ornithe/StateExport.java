package dev.aeroclicker.bridge.ornithe;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicLong;

import net.fabricmc.api.ClientModInitializer;

/**
 * Publishes the client state AeroClicker cannot observe from outside the game for Minecraft
 * 1.8.9 / Ornithe (Fabric): the selected hotbar slot, whether any screen (inventory, chat,
 * chest, ...) is open, whether the held item is a block, whether it is a sword or a bed, whether
 * a living entity is under or just beside the crosshair, and whether the crosshair block is
 * interactive. It only ever reads; nothing is sent to the server and no input is changed.
 *
 * <p>Armor stands are excluded from every "living entity" test, matching the modern bridge:
 * servers use them for floating text, and they are decor rather than targets.</p>
 *
 * <p>The state goes to {@code $XDG_RUNTIME_DIR/aeroclicker-mc.state} as one line:
 * {@code slot=<0-8 or -1> screen=<0|1> ms=<epoch milliseconds> block=<0|1|-1>
 * sword=<0|1|-1> target=<0|1|-1> bed=<0|1|-1> look=<0|1|-1> water=<0|1|-1>
 * ground=<0|1|-1> hurt=<counter> hit=<counter> back=<counter> hground=<0|1|-1> hwater=<0|1|-1>
 * focus=<0|1|-1> interactive=<0|1|-1>}.</p>
 *
 * <p>Everything about the game is reached through reflection against the Ornithe intermediary
 * names ({@code net.minecraft.unmapped.C_*}, {@code m_*}, {@code f_*}) that a Fabric 1.8.9
 * runtime exposes. The attack hit counter is fed by {@code AttackMixin}, which hooks
 * {@code EntityPlayer.attackTargetEntityWithCurrentItem} on the client.</p>
 *
 * <p>The 1.8 protocol has no client-visible damage-event packet, so the damage source is never
 * available and attacker attribution is done locally from a vanished projectile, a nearby
 * swinging entity, or (only as a last resort) knockback. Fall, fire, lava, drowning and other
 * environmental damage raise {@code hurtTime} too, so without one of those cues the counter
 * deliberately stays still.</p>
 */
public final class StateExport implements ClientModInitializer {
    private static final Path STATE = Paths.get(
            System.getenv().getOrDefault("XDG_RUNTIME_DIR", "/tmp"), "aeroclicker-mc.state");
    private static final Path TEMP = STATE.resolveSibling(STATE.getFileName() + ".tmp");
    private static final AtomicLong ATTACKS = new AtomicLong();

    private static final long FAST_INTERVAL_MS = 10;
    private static final int FULL_EVERY = 5;
    private static final long HEARTBEAT_MS = 500;
    private static final double TARGET_REACH = 3.5;
    private static final double TARGET_BOX_PAD = 0.02;
    private static final double TARGET_NEAR_PAD = 0.25;
    private static final double BLOCK_LEAD = 0.5;

    /**
     * Ornithe intermediary class names of Minecraft 1.8.9 blocks whose right click interacts
     * instead of placing. Matched against the whole superclass chain so modded subclasses are
     * covered too. 1.8.9 has no client-side menu-provider query, so they are listed explicitly.
     */
    private static final String[] INTERACTIVE_BLOCK_CLASSES = {
        "net.minecraft.unmapped.C_23969718", // BlockDoor
        "net.minecraft.unmapped.C_69835601", // BlockTrapDoor
        "net.minecraft.unmapped.C_19120995", // BlockFenceGate
        "net.minecraft.unmapped.C_75957563", // BlockBed
        "net.minecraft.unmapped.C_66522575", // BlockButton
        "net.minecraft.unmapped.C_03839261", // BlockLever
        "net.minecraft.unmapped.C_55673389", // BlockSign
        "net.minecraft.unmapped.C_62418920", // BlockNote
        "net.minecraft.unmapped.C_88996113", // BlockJukebox
        "net.minecraft.unmapped.C_64823218", // BlockCake
        "net.minecraft.unmapped.C_89496465", // BlockCauldron
        "net.minecraft.unmapped.C_16346676", // BlockFlowerPot
        "net.minecraft.unmapped.C_91643418", // BlockRedstoneDiode
        "net.minecraft.unmapped.C_73034413", // BlockRedstoneRepeater
        "net.minecraft.unmapped.C_81168785", // BlockRedstoneComparator
        "net.minecraft.unmapped.C_57247398", // BlockChest
        "net.minecraft.unmapped.C_70629407", // BlockWorkbench
        "net.minecraft.unmapped.C_83152105", // BlockFurnace
        "net.minecraft.unmapped.C_41649100", // BlockAnvil
        "net.minecraft.unmapped.C_34320098", // BlockEnchantmentTable
        "net.minecraft.unmapped.C_79298269", // BlockBeacon
        "net.minecraft.unmapped.C_06250119", // BlockHopper
        "net.minecraft.unmapped.C_54163610", // BlockDropper
        "net.minecraft.unmapped.C_75648698", // BlockDispenser
        "net.minecraft.unmapped.C_71405804", // BlockBrewingStand
        "net.minecraft.unmapped.C_54274409", // BlockCommandBlock
        "net.minecraft.unmapped.C_39027719", // BlockDaylightDetector
        "net.minecraft.unmapped.C_63498166", // BlockEnderChest
        "net.minecraft.unmapped.C_11176054", // BlockDragonEgg
    };

    /** Intermediary classes of 1.8.9 crop blocks; a crop item never opens the right gate. */
    private static final String[] CROP_BLOCK_CLASSES = {
        "net.minecraft.unmapped.C_62147686", // BlockCrops
        "net.minecraft.unmapped.C_05963319", // BlockCarrot
        "net.minecraft.unmapped.C_88513211", // BlockPotato
        "net.minecraft.unmapped.C_96081713", // BlockStem
        "net.minecraft.unmapped.C_27773343", // BlockNetherWart
        "net.minecraft.unmapped.C_98800562", // BlockCocoa
    };

    /** Intermediary classes of projectiles recognized by the 1.8.9 bridge. */
    private static final String[] PROJECTILE_CLASSES = {
        "net.minecraft.unmapped.C_29057998", // EntityArrow
        "net.minecraft.unmapped.C_31247841", // EntitySnowball
        "net.minecraft.unmapped.C_90250117", // EntityEgg
        "net.minecraft.unmapped.C_45955098", // EntityPotion
        "net.minecraft.unmapped.C_34253829", // EntityFireball
        "net.minecraft.unmapped.C_91669761", // EntityLargeFireball
        "net.minecraft.unmapped.C_61207947", // EntitySmallFireball
        "net.minecraft.unmapped.C_03289195", // EntityWitherSkull
    };

    private static final String[] ARMOR_STAND_CLASSES = {
        "net.minecraft.unmapped.C_32974152", // EntityArmorStand
    };

    private static final String FIREBALL_CLASS = "net.minecraft.unmapped.C_34253829";

    public StateExport() {
    }

    @Override
    public void onInitializeClient() {
        start();
    }

    public static void start() {
        Thread thread = new Thread(new Runnable() {
            @Override
            public void run() {
                loop();
            }
        }, "aeroclicker-bridge");
        thread.setDaemon(true);
        thread.start();
    }

    /**
     * Counts every client-side attack on a living entity. AttackMixin calls this at the head of
     * EntityPlayer.attackTargetEntityWithCurrentItem, so it matches the left-click attack even
     * when 1.8.9's swing animation does not restart (rapid clicks). Integrated-server copies are
     * ignored by comparing the player with the client player.
     */
    public static void onAttack(Object player, Object target) {
        try {
            Class<?> mc = Class.forName("net.minecraft.client.Minecraft");
            Object client = mc.getMethod("m_20213497").invoke(null);
            if (client == null || player == null || target == null) return;
            Field clientPlayer = findField(mc, "f_28396371");
            if (clientPlayer == null || player != clientPlayer.get(client)) return;
            if (target == player) return;
            Class<?> living = Class.forName("net.minecraft.unmapped.C_74425583");
            if (!living.isInstance(target) || isArmorStandEntity(target)) return;
            ATTACKS.incrementAndGet();
        } catch (Throwable ignored) {
            // A missing mapping only leaves the hit counter unchanged.
        }
    }

    private static boolean isArmorStandEntity(Object e) {
        for (Class<?> c = e.getClass(); c != null; c = c.getSuperclass()) {
            String n = c.getName();
            if (matches(n, ARMOR_STAND_CLASSES) ||
                n.endsWith("ArmorStand") || n.endsWith("ArmorStandEntity")) return true;
        }
        return false;
    }

    private static boolean matches(String name, String[] knownNames) {
        for (String known : knownNames) {
            if (known.equals(name)) return true;
        }
        return false;
    }

    private static void loop() {
        String last = "";
        long lastWrite = 0;
        Binding binding = null;
        Snapshot lastSnap = null;
        long lastHurt = -2;
        long lastHit = -2;
        int tick = 0;
        while (true) {
            try {
                if (binding == null) binding = new Binding();
                Object mc = binding.getInstance.invoke(null);
                Object player = mc == null ? null : binding.player.get(mc);

                // Fast pass: only the counters that drive the combat resets. The snapshot below
                // has already run once, so lastPlayer/lastHurtTime/lastHealth are seeded.
                if (player != null && player == binding.lastPlayer) {
                    // Sample projectiles on the fast pass too: an arrow can cover three blocks
                    // in one 50 ms tick, so the full pass can miss the tick it spends next to
                    // the player before landing.
                    binding.trackProjectiles(mc, player);
                    binding.sampleMotion(player);
                    int ground = binding.groundState(player);
                    int water = binding.waterState(player);
                    long hurt = binding.hurtState(mc, player, ground, water);
                    long hit = binding.hitState(mc, player);
                    long back = binding.backCounter;
                    long seen = binding.seenCounter;
                    int hground = binding.hurtGround;
                    int hwater = binding.hurtWater;
                    boolean changed = (hurt >= 0 && hurt != lastHurt) ||
                                      (hit >= 0 && hit != lastHit);
                    if (changed && lastSnap != null) {
                        long outHurt = hurt >= 0 ? hurt : lastHurt;
                        long outHit = hit >= 0 ? hit : lastHit;
                        long now = System.currentTimeMillis();
                        write(wire(lastSnap, now, outHurt, outHit, back, seen, hground, hwater));
                        last = stateString(lastSnap, outHurt, outHit, back, seen, hground, hwater);
                        lastWrite = now;
                    }
                    if (hurt >= 0) lastHurt = hurt;
                    if (hit >= 0) lastHit = hit;
                }

                // Full pass: the gates and the item/window state, at the old 50 ms cadence.
                if (tick++ % FULL_EVERY == 0) {
                    Snapshot snap = snapshot(binding);
                    lastSnap = snap;
                    if (snap.hurt >= 0) lastHurt = snap.hurt;
                    if (snap.hit >= 0) lastHit = snap.hit;
                    String state = stateString(snap, snap.hurt, snap.hit, snap.back,
                                               snap.seen, snap.hground, snap.hwater);
                    long now = System.currentTimeMillis();
                    if (!state.equals(last) || now - lastWrite >= HEARTBEAT_MS) {
                        write(wire(snap, now, snap.hurt, snap.hit, snap.back,
                                   snap.seen, snap.hground, snap.hwater));
                        last = state;
                        lastWrite = now;
                    }
                }
                Thread.sleep(FAST_INTERVAL_MS);
            } catch (InterruptedException e) {
                return;
            } catch (Throwable t) {
                // Never let a transient client state (world teardown, resource reload) kill the
                // bridge. "Unknown" reads as "pause" on the app's side.
                try {
                    write("slot=-1 screen=1 ms=" + System.currentTimeMillis()
                          + " block=-1 sword=-1 target=-1 bed=-1 look=-1 water=-1 ground=-1"
                          + " hurt=-1 hit=-1 back=-1 seen=-1 hground=-1 hwater=-1 focus=-1"
                          + " interactive=-1");
                    Thread.sleep(HEARTBEAT_MS);
                } catch (Throwable ignored) {
                    return;
                }
            }
        }
    }

    private static String stateString(Snapshot s, long hurt, long hit, long back, long seen,
                                      int hground, int hwater) {
        return s.line + " block=" + s.block
             + " sword=" + s.sword + " target=" + s.target
             + " bed=" + s.bed + " look=" + s.look
             + " water=" + s.water + " ground=" + s.ground
             + " hurt=" + hurt + " hit=" + hit
             + " back=" + back + " seen=" + seen
             + " hground=" + hground + " hwater=" + hwater
             + " focus=" + s.focus + " interactive=" + s.interactive;
    }

    private static String wire(Snapshot s, long now, long hurt, long hit, long back, long seen,
                               int hground, int hwater) {
        String body = stateString(s, hurt, hit, back, seen, hground, hwater);
        return s.line + " ms=" + now + body.substring(s.line.length());
    }

    private static Snapshot snapshot(Binding b) throws ReflectiveOperationException {
        Object mc = b.getInstance.invoke(null);
        Object player = mc == null ? null : b.player.get(mc);
        if (player == null) {
            b.prevGround = -1;
            b.prevWater = -1;
            return new Snapshot("slot=-1 screen=1", -1, -1, -1, -1, -1, -1, -1,
                                b.hurtCounter, b.seenCounter, ATTACKS.get(), b.backCounter,
                                b.hurtGround, b.hurtWater, b.focusState(), b.interactiveState(mc, null));
        }
        if (player != b.lastPlayer) {
            b.lastPlayer = player;
            b.lastHurtTime = -1;
            b.lastHealth = -1.0f;
            b.lastHurtRiseMs = -1_000_000L;
            b.lastHealthDropMs = -1_000_000L;
            b.pendingTick = false;
            b.pendingGround = -1;
            b.pendingWater = -1;
            b.pendingUntilMs = -1;
            b.pendingStartedMs = -1_000_000L;
            b.lastProjectiles = new ArrayList<Binding.Track>();
            b.pendingProjectileSide = 0;
            b.pendingProjectilePolls = 0;
            b.prevGround = -1;
            b.prevWater = -1;
            b.hurtGround = -1;
            b.hurtWater = -1;
            b.lastMotionX = Double.NaN;
            b.lastMotionZ = Double.NaN;
            b.knockbackAtMs = -1_000_000L;
        }
        Object inventory = b.inventoryField.get(player);
        int slot = b.currentSlotField.getInt(inventory);
        String line = "slot=" + (slot >= 0 && slot < 9 ? slot : -1)
                    + " screen=" + (screenOpen(b, mc) ? 1 : 0);
        b.sampleMotion(player);
        final int ground = b.groundState(player);
        final int water = b.waterState(player);
        long hurt = b.hurtState(mc, player, ground, water);
        long hit = b.hitState(mc, player);
        return new Snapshot(line, b.blockState(inventory, slot),
                            b.swordState(inventory, slot), b.targetState(mc, player),
                            b.bedState(inventory, slot), b.lookState(mc, player),
                            water, ground,
                            hurt, b.seenCounter, hit, b.backCounter,
                            b.hurtGround, b.hurtWater, b.focusState(),
                            b.interactiveState(mc, player));
    }

    private static final class Snapshot {
        final String line;
        final int block;
        final int sword;
        final int target;
        final int bed;
        final int look;
        final int water;
        final int ground;
        final int hground;
        final int hwater;
        final int focus;
        final int interactive;
        final long hurt;
        final long seen;
        final long hit;
        final long back;

        Snapshot(String line, int block, int sword, int target, int bed, int look, int water,
                 int ground, long hurt, long seen, long hit, long back, int hground,
                 int hwater, int focus, int interactive) {
            this.line = line;
            this.block = block;
            this.sword = sword;
            this.target = target;
            this.bed = bed;
            this.look = look;
            this.water = water;
            this.ground = ground;
            this.hground = hground;
            this.hwater = hwater;
            this.focus = focus;
            this.interactive = interactive;
            this.hurt = hurt;
            this.seen = seen;
            this.hit = hit;
            this.back = back;
        }
    }

    private static boolean screenOpen(Binding b, Object mc) {
        try {
            return b.screenField.get(mc) != null;
        } catch (ReflectiveOperationException | RuntimeException e) {
            return true;   // cannot tell -> pause rather than click blindly
        }
    }

    /** Finds a field anywhere in the class hierarchy and makes it readable. */
    private static Field findField(Class<?> type, String name) {
        for (Class<?> c = type; c != null; c = c.getSuperclass()) {
            try {
                Field f = c.getDeclaredField(name);
                f.setAccessible(true);
                return f;
            } catch (NoSuchFieldException ignored) {
                // Keep looking up the hierarchy.
            } catch (RuntimeException ignored) {
                return null;
            }
        }
        return null;
    }

    private static Field requireField(Class<?> type, String name) throws NoSuchFieldException {
        Field f = findField(type, name);
        if (f == null) throw new NoSuchFieldException(type.getName() + "." + name);
        return f;
    }

    private static Method optionalMethod(Class<?> type, String name, Class<?>... args) {
        if (type == null) return null;
        try {
            return type.getMethod(name, args);
        } catch (ReflectiveOperationException | RuntimeException e) {
            return null;
        }
    }

    private static Class<?> optionalClass(String name) {
        try {
            return Class.forName(name);
        } catch (Throwable t) {
            return null;
        }
    }

    /** True when the block class or one of its superclasses is a right-click interaction. */
    private static boolean isInteractiveBlock(Object block) {
        for (Class<?> c = block.getClass(); c != null; c = c.getSuperclass()) {
            if (matches(c.getName(), INTERACTIVE_BLOCK_CLASSES)) return true;
        }
        return false;
    }

    /** Write through a temporary file so the app never sees a half-written line. */
    private static void write(String line) throws java.io.IOException {
        Files.write(TEMP, (line + "\n").getBytes(StandardCharsets.UTF_8));
        try {
            Files.move(TEMP, STATE, StandardCopyOption.REPLACE_EXISTING,
                       StandardCopyOption.ATOMIC_MOVE);
        } catch (AtomicMoveNotSupportedException e) {
            Files.move(TEMP, STATE, StandardCopyOption.REPLACE_EXISTING);
        }
    }

    private static final class Binding {
        final Method getInstance;
        final Field player;
        final Field worldField;
        final Field screenField;
        final Field hitResult;
        final Field crosshairEntity;
        final Field controllerField;
        final Method reachMethod;
        final Field inventoryField;
        final Field currentSlotField;
        final Method currentItemMethod;
        final Field stackSizeField;
        final Method stackItemMethod;
        final List<Class<?>> placeableItemClasses = new ArrayList<Class<?>>();
        final Class<?> itemBlockClass;
        final Method blockItemBlock;
        final Class<?> itemBedClass;
        final Class<?> itemSwordClass;
        final Object itemRegistry;
        final Method registryGetKey;
        final Class<?> vec3Class;
        final Constructor<?> vec3Ctor;
        final Field vecX;
        final Field vecY;
        final Field vecZ;
        final Class<?> aabbClass;
        final Method aabbExpand;
        final Method aabbIntercept;
        final Field hitTypeField;
        final Field hitVecField;
        final Field entityHitField;
        final Field blockPosField;
        final Class<?> blockPosClass;
        final Class<?> livingClass;
        final Class<?> entityClass;
        final Field hurtTime;
        final Method getHealth;
        final Field onGround;
        final Method isInWater;
        final Method isSneaking;
        final Field posX;
        final Field posY;
        final Field posZ;
        final Field motionX;
        final Field motionY;
        final Field motionZ;
        final Field ticksExisted;
        final Method getPositionEyes;
        final Method getLookVec;
        final Method getBoundingBox;
        final Field swingInProgress;
        final Field swingProgressInt;
        final Method worldGetEntities;
        final Method worldGetBlockState;
        final Method stateGetBlock;
        final Method worldRayTrace;
        final Method focusMethod;
        final Field arrowOwner;
        final Class<?> arrowClass;
        final Field fireballOwner;
        final Class<?> fireballClass;
        final Method throwableOwner;
        final Class<?> throwableClass;

        int prevGround = -1;
        int prevWater = -1;
        int hurtGround = -1;
        int hurtWater = -1;
        Object lastPlayer;
        int lastHurtTime = -1;
        float lastHealth = -1.0f;
        long lastHurtRiseMs = -1_000_000L;
        long lastHealthDropMs = -1_000_000L;
        boolean pendingTick;
        int pendingGround = -1;
        int pendingWater = -1;
        long pendingUntilMs = -1;
        long pendingStartedMs = -1_000_000L;
        long hurtCounter;
        long backCounter;
        long seenCounter;
        List<Track> lastProjectiles = new ArrayList<Track>();
        int pendingProjectileSide;
        int pendingProjectilePolls;
        double lastMotionX = Double.NaN;
        double lastMotionZ = Double.NaN;
        long knockbackAtMs = -1_000_000L;
        int knockbackSide;

        Binding() throws ReflectiveOperationException {
            Class<?> mc = Class.forName("net.minecraft.client.Minecraft");
            getInstance = mc.getMethod("m_20213497");
            player = requireField(mc, "f_28396371");
            worldField = requireField(mc, "f_26407825");
            screenField = requireField(mc, "f_70816363");
            hitResult = requireField(mc, "f_81460813");
            crosshairEntity = findField(mc, "f_30642501");
            controllerField = findField(mc, "f_17639899");
            reachMethod = controllerField == null ? null
                    : optionalMethod(controllerField.getType(), "m_36718273");

            entityClass = Class.forName("net.minecraft.unmapped.C_42232651");
            livingClass = Class.forName("net.minecraft.unmapped.C_74425583");
            final Class<?> inventoryClass =
                    Class.forName("net.minecraft.unmapped.C_87542771");
            inventoryField = requireField(Class.forName("net.minecraft.unmapped.C_40996800"),
                                          "f_29439708");
            currentSlotField = requireField(inventoryClass, "f_13682807");
            currentItemMethod = inventoryClass.getMethod("m_27760697");

            final Class<?> stackClass = Class.forName("net.minecraft.unmapped.C_88708284");
            stackItemMethod = stackClass.getMethod("m_23235460");
            stackSizeField = findField(stackClass, "f_60602012");

            itemBlockClass = optionalClass("net.minecraft.unmapped.C_71827890");
            blockItemBlock = itemBlockClass == null ? null
                    : optionalMethod(itemBlockClass, "m_96251309");
            itemBedClass = optionalClass("net.minecraft.unmapped.C_11019538");
            itemSwordClass = optionalClass("net.minecraft.unmapped.C_64104387");
            addPlaceable(itemBlockClass);
            addPlaceable(itemBedClass);
            addPlaceable(optionalClass("net.minecraft.unmapped.C_75021297"));
            addPlaceable(optionalClass("net.minecraft.unmapped.C_04110931"));
            addPlaceable(optionalClass("net.minecraft.unmapped.C_92325241"));
            addPlaceable(optionalClass("net.minecraft.unmapped.C_87525310"));
            // 1.8.9 items that place a block but do not extend ItemBlock. LilyPad extends
            // ItemBlock indirectly through ItemColored, but keep it explicit alongside redstone.
            addPlaceable(optionalClass("net.minecraft.unmapped.C_67330289"));
            addPlaceable(optionalClass("net.minecraft.unmapped.C_48314562"));

            Object reg = null;
            Method regGetKey = null;
            try {
                Class<?> itemClass = Class.forName("net.minecraft.unmapped.C_98888256");
                Field regField = findField(itemClass, "f_01608225");
                if (regField != null) reg = regField.get(null);
                Class<?> registryClass = Class.forName("net.minecraft.unmapped.C_80713356");
                regGetKey = registryClass.getMethod("m_55287479", Object.class);
            } catch (ReflectiveOperationException | RuntimeException ignored) {
                reg = null;
                regGetKey = null;
            }
            itemRegistry = reg;
            registryGetKey = regGetKey;

            vec3Class = Class.forName("net.minecraft.unmapped.C_94584382");
            vec3Ctor = vec3Class.getConstructor(double.class, double.class, double.class);
            vecX = requireField(vec3Class, "f_96140729");
            vecY = requireField(vec3Class, "f_95060918");
            vecZ = requireField(vec3Class, "f_88390642");
            aabbClass = Class.forName("net.minecraft.unmapped.C_82690114");
            aabbExpand = aabbClass.getMethod("m_76425512", double.class, double.class,
                                             double.class);
            aabbIntercept = aabbClass.getMethod("m_06512568", vec3Class, vec3Class);

            Class<?> mopClass = Class.forName("net.minecraft.unmapped.C_24654288");
            hitTypeField = requireField(mopClass, "f_92820457");
            hitVecField = requireField(mopClass, "f_94083482");
            entityHitField = requireField(mopClass, "f_38514196");
            blockPosField = requireField(mopClass, "f_40347197");
            blockPosClass = Class.forName("net.minecraft.unmapped.C_32594356");

            hurtTime = requireField(livingClass, "f_51635995");
            getHealth = livingClass.getMethod("m_09697920");
            onGround = requireField(entityClass, "f_47825615");
            isInWater = entityClass.getMethod("m_26067036");
            isSneaking = optionalMethod(entityClass, "m_40164672");
            posX = requireField(entityClass, "f_78826675");
            posY = requireField(entityClass, "f_31030949");
            posZ = requireField(entityClass, "f_97691941");
            motionX = requireField(entityClass, "f_24826402");
            motionY = requireField(entityClass, "f_35148123");
            motionZ = requireField(entityClass, "f_21201587");
            ticksExisted = requireField(entityClass, "f_41909716");
            getPositionEyes = entityClass.getMethod("m_53162711", float.class);
            getLookVec = entityClass.getMethod("m_07686161");
            getBoundingBox = entityClass.getMethod("m_41837471");
            swingInProgress = findField(livingClass, "f_02492148");
            swingProgressInt = findField(livingClass, "f_06061990");

            Class<?> worldClass = worldField.getType();
            worldGetEntities = worldClass.getMethod("m_11058721", Class.class, aabbClass);
            worldGetBlockState = worldClass.getMethod("m_77852500", blockPosClass);
            worldRayTrace = worldClass.getMethod("m_39818017", vec3Class, vec3Class,
                                                 boolean.class, boolean.class, boolean.class);
            Class<?> stateClass = Class.forName("net.minecraft.unmapped.C_15815210");
            stateGetBlock = stateClass.getMethod("m_41958956");

            Method focus = null;
            try {
                Class<?> display = Class.forName("org.lwjgl.opengl.Display");
                focus = display.getMethod("isActive");
            } catch (Throwable ignored) {
                focus = null;
            }
            focusMethod = focus;

            arrowClass = optionalClass("net.minecraft.unmapped.C_29057998");
            arrowOwner = arrowClass == null ? null : findField(arrowClass, "f_51018179");
            fireballClass = optionalClass("net.minecraft.unmapped.C_34253829");
            fireballOwner = fireballClass == null ? null
                    : findField(fireballClass, "f_01790831");
            throwableClass = optionalClass("net.minecraft.unmapped.C_55297509");
            throwableOwner = throwableClass == null ? null
                    : optionalMethod(throwableClass, "m_13116702");
        }

        private void addPlaceable(Class<?> type) {
            if (type != null) placeableItemClasses.add(type);
        }

        private Object heldStack(Object inventory) throws ReflectiveOperationException {
            int slot = currentSlotField.getInt(inventory);
            if (slot < 0 || slot >= 9) return null;
            return currentItemMethod.invoke(inventory);
        }

        private boolean isEmpty(Object stack) throws ReflectiveOperationException {
            if (stack == null) return true;
            if (stackItemMethod.invoke(stack) == null) return true;
            if (stackSizeField != null && stackSizeField.getInt(stack) <= 0) return true;
            return false;
        }

        /**
         * 1 = a placeable block item, 0 = anything else or an empty hand, -1 = cannot tell.
         *
         * <p>In 1.8.9 crops are {@code ItemSeeds}/{@code ItemSeedFood}, not block items, so a
         * carrot or seed never opens the right clicker's placeable-block gate. The crop check
         * below keeps modded crop block-items out for the same reason.</p>
         */
        int blockState(Object inventory, int slot) {
            if (inventory == null || slot < 0) return 0;
            try {
                Object stack = heldStack(inventory);
                if (isEmpty(stack)) return 0;
                Object item = stackItemMethod.invoke(stack);
                if (item == null) return 0;
                boolean placeable = false;
                for (Class<?> type : placeableItemClasses) {
                    if (type.isInstance(item)) {
                        placeable = true;
                        break;
                    }
                }
                if (!placeable) return 0;
                if (itemBlockClass != null && itemBlockClass.isInstance(item) &&
                    isCropItem(item)) {
                    return 0;
                }
                return 1;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        private boolean isCropItem(Object item) {
            if (blockItemBlock == null) return false;
            try {
                Object block = blockItemBlock.invoke(item);
                if (block == null) return false;
                for (Class<?> c = block.getClass(); c != null; c = c.getSuperclass()) {
                    String name = c.getName();
                    if (matches(name, CROP_BLOCK_CLASSES)) return true;
                    String simple = c.getSimpleName().toLowerCase(java.util.Locale.ROOT);
                    if (simple.contains("crop") || simple.contains("stem") ||
                        simple.contains("sweetberry") || simple.contains("cavevines") ||
                        simple.contains("netherwart") || simple.contains("cocoa") ||
                        simple.contains("kelp")) {
                        return true;
                    }
                }
            } catch (ReflectiveOperationException | RuntimeException ignored) {
                // Treat an unreadable block as non-crop.
            }
            return false;
        }

        private Object itemId(Object item) throws ReflectiveOperationException {
            if (itemRegistry == null || registryGetKey == null) return null;
            return registryGetKey.invoke(itemRegistry, item);
        }

        /** 1 = a sword is held, 0 = anything else or an empty hand, -1 = cannot tell. */
        int swordState(Object inventory, int slot) {
            if (inventory == null || slot < 0) return 0;
            try {
                Object stack = heldStack(inventory);
                if (isEmpty(stack)) return 0;
                Object item = stackItemMethod.invoke(stack);
                if (item == null) return 0;
                if (itemSwordClass != null && itemSwordClass.isInstance(item)) return 1;
                Object id = itemId(item);
                return id != null && id.toString().endsWith("_sword") ? 1 : 0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        /** 1 = a bed is held, 0 = anything else or an empty hand, -1 = cannot tell. */
        int bedState(Object inventory, int slot) {
            if (inventory == null || slot < 0) return 0;
            try {
                Object stack = heldStack(inventory);
                if (isEmpty(stack)) return 0;
                Object item = stackItemMethod.invoke(stack);
                if (item == null) return 0;
                if (itemBedClass != null && itemBedClass.isInstance(item)) return 1;
                Object id = itemId(item);
                if (id != null) {
                    String name = id.toString();
                    return (name.endsWith("_bed") || name.equals("bed") ||
                            name.endsWith(":bed")) ? 1 : 0;
                }
                return 0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        /** 0 = MISS/other, 1 = block, 2 = entity. */
        private int hitKind(Object hit) {
            if (hit == null) return 0;
            try {
                Object type = hitTypeField.get(hit);
                if (type instanceof Enum) {
                    Enum<?> e = (Enum<?>) type;
                    String name = e.name();
                    if ("BLOCK".equals(name)) return 1;
                    if ("ENTITY".equals(name)) return 2;
                    if ("MISS".equals(name)) return 0;
                    int ordinal = e.ordinal();
                    if (ordinal == 1) return 1;
                    if (ordinal == 2) return 2;
                }
            } catch (ReflectiveOperationException | RuntimeException ignored) {
                // Fall through as unknown.
            }
            return 0;
        }

        private boolean isBlockHit(Object hit) {
            return hitKind(hit) == 1;
        }

        private boolean isEntityHit(Object hit) {
            return hitKind(hit) == 2;
        }

        private Object eyePos(Object self) throws ReflectiveOperationException {
            return getPositionEyes.invoke(self, 1.0f);
        }

        private float reachOf(Object mc) {
            if (controllerField != null && reachMethod != null) {
                try {
                    Object controller = controllerField.get(mc);
                    if (controller != null) {
                        return ((Number) reachMethod.invoke(controller)).floatValue();
                    }
                } catch (ReflectiveOperationException | RuntimeException ignored) {
                    // Use vanilla's default reach below.
                }
            }
            return 4.5f;
        }

        /**
         * 1 = the crosshair is on a block (or within half a block of one), 0 = air or an
         * entity, -1 = cannot tell.
         */
        int lookState(Object mc, Object self) {
            if (hitResult == null) return -1;
            try {
                Object hit = hitResult.get(mc);
                if (isBlockHit(hit)) return 1;
                if (isEntityHit(hit)) return 0;
                if (hit == null || self == null) return 0;
                if (crosshairEntity != null && crosshairEntity.get(mc) != null) return 0;
                return blockJustBeyond(mc, self) ? 1 : 0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        private boolean blockJustBeyond(Object mc, Object self) {
            try {
                Object world = worldField.get(mc);
                if (world == null) return false;
                Object eye = eyePos(self);
                Object look = getLookVec.invoke(self);
                if (eye == null || look == null) return false;
                double reach = reachOf(mc) + BLOCK_LEAD;
                double dx = vecX.getDouble(look) * reach;
                double dy = vecY.getDouble(look) * reach;
                double dz = vecZ.getDouble(look) * reach;
                Object end = vec3Ctor.newInstance(
                        vecX.getDouble(eye) + dx,
                        vecY.getDouble(eye) + dy,
                        vecZ.getDouble(eye) + dz);
                Object hit = worldRayTrace.invoke(world, eye, end, Boolean.FALSE, Boolean.FALSE,
                                                  Boolean.TRUE);
                return isBlockHit(hit);
            } catch (ReflectiveOperationException | RuntimeException e) {
                return false;
            }
        }

        /**
         * 1 when the crosshair is on a block that reacts to a use instead of taking a placed
         * block, 0 otherwise, -1 when this mapping cannot tell. Sneaking is excluded because
         * vanilla then places the held block.
         */
        int interactiveState(Object mc, Object player) {
            if (hitResult == null || worldField == null || worldGetBlockState == null ||
                stateGetBlock == null) {
                return -1;
            }
            try {
                Object hit = hitResult.get(mc);
                if (!isBlockHit(hit)) return 0;
                Object world = worldField.get(mc);
                if (world == null) return 0;
                Object pos = blockPosField.get(hit);
                if (pos == null) return 0;
                Object state = worldGetBlockState.invoke(world, pos);
                if (state == null) return 0;
                Object block = stateGetBlock.invoke(state);
                if (block == null || !isInteractiveBlock(block)) return 0;
                if (isSneaking != null && player != null &&
                    Boolean.TRUE.equals(isSneaking.invoke(player))) {
                    return 0;
                }
                return 1;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        int waterState(Object self) {
            try {
                return Boolean.TRUE.equals(isInWater.invoke(self)) ? 1 : 0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        int groundState(Object self) {
            try {
                return onGround.getBoolean(self) ? 1 : 0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        int focusState() {
            if (focusMethod == null) return -1;
            try {
                return Boolean.TRUE.equals(focusMethod.invoke(null)) ? 1 : 0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        /** 1 only for an exact crosshair hit on a living entity, 0 otherwise, -1 unknown. */
        int exactTargetState(Object mc, Object self) {
            if (hitResult == null || entityHitField == null || livingClass == null) return -1;
            try {
                Object hit = hitResult.get(mc);
                if (!isEntityHit(hit)) return 0;
                Object entity = entityHitField.get(hit);
                return entity != null && entity != self && !isArmorStand(entity) &&
                       livingClass.isInstance(entity) ? 1 : 0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        long hurtState(Object mc, Object self, int nowGround, int nowWater) {
            if (hurtTime == null) return -1;
            try {
                int hurtNow = hurtTime.getInt(self);
                float health = healthOf(self);
                if (lastHurtTime < 0) {
                    lastHurtTime = hurtNow;
                } else {
                    long wallNow = System.nanoTime() / 1_000_000L;
                    boolean hurtRose = hurtNow > lastHurtTime;
                    boolean healthFell = health >= 0.0f && lastHealth >= 0.0f &&
                                         health < lastHealth - 0.01f;
                    boolean newTick = false;
                    boolean sameTick = false;
                    if (hurtRose && healthFell) {
                        newTick = true;
                    } else if (hurtRose) {
                        if (wallNow - lastHealthDropMs <= 100) sameTick = true;
                        else newTick = true;
                    } else if (healthFell) {
                        if (wallNow - lastHurtRiseMs <= 100) sameTick = true;
                        else newTick = true;
                    }
                    if (hurtRose) lastHurtRiseMs = wallNow;
                    if (healthFell) lastHealthDropMs = wallNow;
                    if (newTick) {
                        seenCounter++;
                        pendingGround = prevGround >= 0 ? prevGround : nowGround;
                        pendingWater = prevWater >= 0 ? prevWater : nowWater;
                        pendingStartedMs = wallNow;
                        pendingUntilMs = wallNow + 150;
                        pendingTick = true;
                        attributePending(mc, self, true);
                    } else if (pendingTick && wallNow <= pendingUntilMs) {
                        // Knockback and projectile cues can arrive a poll after the health packet.
                        // Do not look for a fresh swinger here: that would let a nearby mob turn a
                        // fall or burn tick into a hit during the retry window.
                        attributePending(mc, self, false);
                    }
                    if (pendingTick && wallNow > pendingUntilMs) pendingTick = false;
                }
                lastHurtTime = hurtNow;
                lastHealth = health;
                prevGround = nowGround;
                prevWater = nowWater;
                return hurtCounter;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        private void attributePending(Object mc, Object self, boolean allowMelee) {
            int side = classifyPending(mc, self, allowMelee);
            if (side == HIT_NONE) return;
            hurtCounter++;
            hurtGround = pendingGround;
            hurtWater = pendingWater;
            if (side == HIT_BEHIND) backCounter++;
            pendingTick = false;
            // A cue belongs to this tick only; leaving a knockback or vanished-projectile flag
            // around could attribute a later fall or fire tick within the window.
            knockbackAtMs = -1_000_000L;
            pendingProjectileSide = HIT_NONE;
            pendingProjectilePolls = 0;
        }

        private float healthOf(Object self) {
            try {
                return ((Number) getHealth.invoke(self)).floatValue();
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1.0f;
            }
        }

        private boolean isAlive(Object entity) {
            float health = healthOf(entity);
            return health < 0.0f || health > 0.0f;
        }

        private static final int HIT_NONE = 0;
        private static final int HIT_FRONT = 1;
        private static final int HIT_BEHIND = 2;

        /**
         * Attributes a hurt event only from an explicit attack cue: a projectile vanishing
         * on the player, a fresh knockback impulse, or a nearby living entity mid-swing.
         * 1.8.9 mobs attack without setting swing state, so knockback is the normal melee
         * cue. Environmental damage (fall, fire, lava, drowning, starvation, cactus) has none
         * of these cues and therefore never raises the hurt counter.
         */
        private int classifyPending(Object mc, Object self, boolean allowMelee) {
            if (pendingProjectilePolls > 0) {
                int side = pendingProjectileSide;
                pendingProjectilePolls = 0;
                pendingProjectileSide = HIT_NONE;
                if (side != HIT_NONE) return side;
            }
            long nowMs = System.nanoTime() / 1_000_000L;
            // A fresh knockback impulse is the normal 1.8.9 mob-melee cue (EntityMob does not
            // set the swing animation). Only accept an impulse near the hurt tick itself so an
            // old push cannot turn a later fall or fire tick into a hit.
            if (knockbackAtMs > 0 && nowMs - knockbackAtMs <= 140
                    && knockbackAtMs + 100 >= pendingStartedMs) {
                knockbackAtMs = -1_000_000L;
                return knockbackSide;
            }
            if (!allowMelee) return HIT_NONE;
            List<Object> entities = nearbyLiving(mc, self);
            if (entities == null || entities.isEmpty()) return HIT_NONE;
            Object swinger = null;
            double swingerDist = Double.MAX_VALUE;
            for (Object entity : entities) {
                double dist = horizontalDistance(entity, self);
                if (dist <= 4.5 && swinging(entity) && dist < swingerDist) {
                    swingerDist = dist;
                    swinger = entity;
                }
            }
            if (swinger != null) return sideOf(swinger, self);
            return HIT_NONE;
        }

        private List<Object> nearbyLiving(Object mc, Object self) {
            if (worldField == null || worldGetEntities == null || getBoundingBox == null ||
                livingClass == null || entityClass == null) {
                return null;
            }
            try {
                Object world = worldField.get(mc);
                if (world == null) return null;
                Object box = getBoundingBox.invoke(self);
                Object search = aabbExpand.invoke(box, 6.0, 6.0, 6.0);
                List<?> found = (List<?>) worldGetEntities.invoke(world, entityClass, search);
                if (found == null) return null;
                List<Object> result = new ArrayList<Object>();
                for (Object entity : found) {
                    if (entity == null || entity == self || isArmorStand(entity)) continue;
                    if (!livingClass.isInstance(entity)) continue;
                    if (!isAlive(entity)) continue;
                    result.add(entity);
                }
                return result;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return null;
            }
        }

        private double horizontalDistance(Object other, Object self) {
            try {
                double dx = posX.getDouble(other) - posX.getDouble(self);
                double dz = posZ.getDouble(other) - posZ.getDouble(self);
                return Math.sqrt(dx * dx + dz * dz);
            } catch (ReflectiveOperationException | RuntimeException e) {
                return Double.MAX_VALUE;
            }
        }

        private boolean swinging(Object entity) {
            if (swingInProgress == null) return false;
            try {
                return swingInProgress.getBoolean(entity);
            } catch (ReflectiveOperationException | RuntimeException e) {
                return false;
            }
        }

        private int sideOf(Object attacker, Object self) {
            if (livingClass != null && livingClass.isInstance(attacker)) {
                return dotTo(attacker, self) < -0.25 ? HIT_BEHIND : HIT_FRONT;
            }
            return projectileBehind(attacker, self) ? HIT_BEHIND : HIT_FRONT;
        }

        private double dotTo(Object other, Object self) {
            try {
                double dx = posX.getDouble(other) - posX.getDouble(self);
                double dz = posZ.getDouble(other) - posZ.getDouble(self);
                return horizontalDot(dx, dz, self);
            } catch (ReflectiveOperationException | RuntimeException e) {
                return 0.0;
            }
        }

        private double horizontalDot(double dx, double dz, Object self) {
            try {
                Object look = getLookVec.invoke(self);
                if (look == null) return 0.0;
                double lx = vecX.getDouble(look);
                double lz = vecZ.getDouble(look);
                double ld = Math.sqrt(lx * lx + lz * lz);
                double d = Math.sqrt(dx * dx + dz * dz);
                if (ld < 1.0e-4 || d < 1.0e-4) return 0.0;
                return (dx * lx + dz * lz) / (d * ld);
            } catch (ReflectiveOperationException | RuntimeException e) {
                return 0.0;
            }
        }

        private boolean projectileBehind(Object projectile, Object self) {
            double[] motion = motionOf(projectile);
            if (motion != null && motion[0] * motion[0] + motion[2] * motion[2] > 1.0e-6) {
                return horizontalDot(motion[0], motion[2], self) > 0.25;
            }
            return dotTo(projectile, self) < -0.25;
        }

        private boolean aimedAtPlayer(Object projectile, Object self, double[] motion) {
            if (motion == null) return true;
            try {
                double dx = posX.getDouble(self) - posX.getDouble(projectile);
                double dz = posZ.getDouble(self) - posZ.getDouble(projectile);
                return dx * motion[0] + dz * motion[2] >= 0.0;
            } catch (ReflectiveOperationException | RuntimeException e) {
                return true;
            }
        }

        private double[] motionOf(Object entity) {
            if (motionX == null || motionY == null || motionZ == null) return null;
            try {
                return new double[] {
                    motionX.getDouble(entity), motionY.getDouble(entity),
                    motionZ.getDouble(entity)
                };
            } catch (ReflectiveOperationException | RuntimeException e) {
                return null;
            }
        }

        void trackProjectiles(Object mc, Object self) {
            if (worldField == null || worldGetEntities == null || entityClass == null ||
                getBoundingBox == null) {
                return;
            }
            try {
                Object world = worldField.get(mc);
                if (world == null) return;
                Object box = getBoundingBox.invoke(self);
                Object search = aabbExpand.invoke(box, 4.0, 4.0, 4.0);
                List<?> found = (List<?>) worldGetEntities.invoke(world, entityClass, search);
                List<Track> now = new ArrayList<Track>();
                if (found != null) {
                    for (Object entity : found) {
                        if (entity == null || entity == self) continue;
                        if (!isProjectile(entity) || ownedByPlayer(entity, self)) continue;
                        double[] motion = motionOf(entity);
                        boolean moving = motion == null ||
                            Math.abs(motion[0]) + Math.abs(motion[1]) + Math.abs(motion[2]) > 0.05;
                        now.add(new Track(entity, horizontalDistance(entity, self),
                                          projectileBehind(entity, self), moving,
                                          aimedAtPlayer(entity, self, motion)));
                    }
                }
                if (pendingProjectilePolls > 0) pendingProjectilePolls--;
                Track vanished = null;
                for (Track was : lastProjectiles) {
                    if (!was.moving || !was.aimed || was.distance > 3.75 ||
                        present(now, was.entity)) continue;
                    if (vanished == null || was.distance < vanished.distance) vanished = was;
                }
                if (vanished != null) {
                    pendingProjectileSide = vanished.behind ? HIT_BEHIND : HIT_FRONT;
                    pendingProjectilePolls = 8;
                }
                lastProjectiles = now;
            } catch (ReflectiveOperationException | RuntimeException ignored) {
                // Missing one sample only costs projectile recognition for one poll.
            }
        }

        void sampleMotion(Object self) {
            double[] motion = motionOf(self);
            if (motion == null) return;
            if (!Double.isNaN(lastMotionX)) {
                double dx = motion[0] - lastMotionX;
                double dz = motion[2] - lastMotionZ;
                double impulse = Math.sqrt(dx * dx + dz * dz);
                double speed = Math.sqrt(motion[0] * motion[0] + motion[2] * motion[2]);
                if (impulse > 0.18 && speed > 0.15) {
                    knockbackSide = horizontalDot(dx, dz, self) > 0.25
                                    ? HIT_BEHIND : HIT_FRONT;
                    knockbackAtMs = System.nanoTime() / 1_000_000L;
                }
            }
            lastMotionX = motion[0];
            lastMotionZ = motion[2];
        }

        private static boolean present(List<Track> tracks, Object entity) {
            for (Track t : tracks) {
                if (t.entity == entity) return true;
            }
            return false;
        }

        /** An arrow, snowball, egg, potion or fireball (including wither skulls). */
        private static boolean isProjectile(Object entity) {
            for (Class<?> c = entity.getClass(); c != null; c = c.getSuperclass()) {
                String name = c.getName();
                if (matches(name, PROJECTILE_CLASSES)) return true;
                if (name.endsWith("Arrow") || name.endsWith("ArrowEntity") ||
                    name.endsWith("Snowball") || name.endsWith("Egg") ||
                    name.endsWith("Potion") || name.endsWith("Fireball") ||
                    name.endsWith("WitherSkull")) {
                    return true;
                }
            }
            return false;
        }

        private boolean ownedByPlayer(Object projectile, Object self) {
            try {
                if (arrowClass != null && arrowOwner != null &&
                    arrowClass.isInstance(projectile)) {
                    return arrowOwner.get(projectile) == self;
                }
                if (fireballClass != null && fireballOwner != null &&
                    fireballClass.isInstance(projectile)) {
                    return fireballOwner.get(projectile) == self;
                }
                if (throwableClass != null && throwableOwner != null &&
                    throwableClass.isInstance(projectile)) {
                    return throwableOwner.invoke(projectile) == self;
                }
            } catch (ReflectiveOperationException | RuntimeException ignored) {
                // Unknown owner: let the projectile count as a possible attacker.
            }
            return false;
        }

        private static final class Track {
            final Object entity;
            final double distance;
            final boolean behind;
            final boolean moving;
            final boolean aimed;

            Track(Object entity, double distance, boolean behind, boolean moving, boolean aimed) {
                this.entity = entity;
                this.distance = distance;
                this.behind = behind;
                this.moving = moving;
                this.aimed = aimed;
            }
        }

        /** Counter that rises once for each client-side attack on a living entity. */
        long hitState(Object mc, Object self) {
            return ATTACKS.get();
        }

        private static boolean isFireball(Object e) {
            for (Class<?> c = e.getClass(); c != null; c = c.getSuperclass()) {
                String n = c.getName();
                if (FIREBALL_CLASS.equals(n)) return true;
                if (n.endsWith("Fireball") || n.endsWith("FireballEntity")) return true;
            }
            return false;
        }

        private static boolean isArmorStand(Object e) {
            for (Class<?> c = e.getClass(); c != null; c = c.getSuperclass()) {
                String n = c.getName();
                if (matches(n, ARMOR_STAND_CLASSES) ||
                    n.endsWith("ArmorStand") || n.endsWith("ArmorStandEntity")) return true;
            }
            return false;
        }

        /** Bitmask: 1 = mob/player, 2 = fireball, 3 = both, 0 = block/nothing/-1 = unknown. */
        int targetState(Object mc, Object self) {
            if (hitResult == null || entityHitField == null || livingClass == null) return -1;
            try {
                Object hit = hitResult.get(mc);
                double maxDist = TARGET_REACH;
                if (hit != null) {
                    if (isEntityHit(hit)) {
                        Object entity = entityHitField.get(hit);
                        if (entity == null || entity == self) return 0;
                        if (isArmorStand(entity)) return 0;
                        if (livingClass.isInstance(entity)) return 1;
                        return isFireball(entity) ? 2 : 0;
                    }
                    if (isBlockHit(hit)) {
                        Object loc = hitVecField.get(hit);
                        if (loc == null) return 0;
                        Object eye = eyePos(self);
                        if (eye == null) return 0;
                        double dx = vecX.getDouble(loc) - vecX.getDouble(eye);
                        double dy = vecY.getDouble(loc) - vecY.getDouble(eye);
                        double dz = vecZ.getDouble(loc) - vecZ.getDouble(eye);
                        double dist = Math.sqrt(dx * dx + dy * dy + dz * dz);
                        if (dist < maxDist) maxDist = dist;
                    }
                }
                return extendedTarget(mc, self, maxDist);
            } catch (ReflectiveOperationException | RuntimeException e) {
                return -1;
            }
        }

        private int extendedTarget(Object mc, Object self, double maxDist) {
            if (worldField == null || worldGetEntities == null || getBoundingBox == null ||
                aabbExpand == null || aabbIntercept == null || getLookVec == null ||
                entityClass == null || livingClass == null || maxDist <= 0.1) {
                return 0;
            }
            try {
                Object world = worldField.get(mc);
                if (world == null) return 0;
                Object ownBox = getBoundingBox.invoke(self);
                double searchPad = TARGET_REACH + 1.0;
                Object search = aabbExpand.invoke(ownBox, searchPad, searchPad, searchPad);
                List<?> entities = (List<?>) worldGetEntities.invoke(world, entityClass, search);
                if (entities == null || entities.isEmpty()) return 0;

                Object eye = eyePos(self);
                Object look = getLookVec.invoke(self);
                if (eye == null || look == null) return 0;
                double x = vecX.getDouble(eye);
                double y = vecY.getDouble(eye);
                double z = vecZ.getDouble(eye);
                Object end = vec3Ctor.newInstance(
                        x + vecX.getDouble(look) * maxDist,
                        y + vecY.getDouble(look) * maxDist,
                        z + vecZ.getDouble(look) * maxDist);
                boolean living = false, fireball = false;
                for (Object entity : entities) {
                    if (entity == null || entity == self || isArmorStand(entity)) continue;
                    boolean isLiving = livingClass.isInstance(entity);
                    if (!isLiving && !isFireball(entity)) continue;
                    Object box = getBoundingBox.invoke(entity);
                    double pad = isLiving ? TARGET_BOX_PAD + TARGET_NEAR_PAD : TARGET_BOX_PAD;
                    Object padded = aabbExpand.invoke(box, pad, pad, pad);
                    Object hit = aabbIntercept.invoke(padded, eye, end);
                    if (hit != null) {
                        if (isLiving) living = true;
                        if (isFireball(entity)) fireball = true;
                    }
                }
                return (living ? 1 : 0) | (fireball ? 2 : 0);
            } catch (ReflectiveOperationException | RuntimeException e) {
                return 0;
            }
        }
    }
}
