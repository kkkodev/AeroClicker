#!/bin/sh
# Builds the Ornithe (Fabric) 1.8.9 AeroClicker bridge mod without Gradle/Loom.
#
# StateExport reaches Minecraft through reflection using Ornithe intermediary names, while
# AttackMixin hooks EntityPlayer.attackTargetEntityWithCurrentItem with one tiny injection.
# The compile classpath is therefore the Fabric loader jar, the Sponge Mixin jar and the
# intermediary Minecraft jar produced by the Ornithe instance. The result is Java 8 bytecode.
#
#   ./tools/mc-bridge-ornithe-1.8.9/build.sh [output-dir]
#
# Overrides: FABRIC_LOADER, MIXIN_JAR, MC_JAR, JAVAC, JAVA (runtime to use when javac is not
# installed).
set -e

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out_dir=${1:-"$here/build"}
javac=${JAVAC:-javac}
jar=${JAR:-$(dirname "$javac")/jar}
command -v "$jar" >/dev/null 2>&1 || jar=jar

# Some distributions install the JDK's modules but only the java/keytool launchers, so javac and
# jar are missing even though jdk.compiler and jdk.jartool are there. Run the compiler and the
# jar tool through those modules instead, so the jar can still be rebuilt.
if ! command -v "$javac" >/dev/null 2>&1; then
    jdk_java=${JAVA:-}
    [ -n "$jdk_java" ] || [ -z "$JAVA_HOME" ] || jdk_java=$JAVA_HOME/bin/java
    jdk_java=${jdk_java:-java}
    [ -x "$jdk_java" ] || { echo "build.sh: no javac, and JAVA=$jdk_java is not executable" >&2; exit 1; }
    "$jdk_java" -m jdk.compiler/com.sun.tools.javac.Main --version >/dev/null 2>&1 || {
        echo "build.sh: $jdk_java has no compiler (jdk.compiler) - install a JDK or set" >&2
        echo "           JAVA=/path/to/jdk/bin/java" >&2
        exit 1
    }
    shim=$(mktemp -d)
    trap 'rm -rf "$shim"' EXIT
    printf '#!/bin/sh\nexec "%s" -m jdk.compiler/com.sun.tools.javac.Main "$@"\n' "$jdk_java" > "$shim/javac"
    printf '#!/bin/sh\nexec "%s" -m jdk.jartool/sun.tools.jar.Main "$@"\n' "$jdk_java" > "$shim/jar"
    chmod +x "$shim/javac" "$shim/jar"
    javac=$shim/javac
    jar=$shim/jar
fi

prism=${PRISM_LAUNCHER_DIR:-"$HOME/.local/share/PrismLauncher"}
loader=${FABRIC_LOADER:-$(ls -1 "$prism/libraries/net/fabricmc/fabric-loader"/*/fabric-loader-*.jar 2>/dev/null | sort -V | tail -n 1)}
[ -f "$loader" ] || { echo "build.sh: no fabric-loader jar (set FABRIC_LOADER)" >&2; exit 1; }

mixin=${MIXIN_JAR:-$(ls -1 "$prism/libraries/net/fabricmc/sponge-mixin"/*/sponge-mixin-*.jar 2>/dev/null | sort -V | tail -n 1)}
[ -f "$mixin" ] || { echo "build.sh: no sponge-mixin jar (set MIXIN_JAR)" >&2; exit 1; }

mc_jar=${MC_JAR:-$(ls -1 "$prism"/instances/*/minecraft/.fabric/remappedJars/minecraft-1.8.9-*/client-intermediary.jar 2>/dev/null | sort -V | tail -n 1)}
[ -f "$mc_jar" ] || { echo "build.sh: no 1.8.9 client-intermediary.jar (launch an Ornithe 1.8.9 instance once or set MC_JAR)" >&2; exit 1; }

# Java 8 bytecode keeps the mod loadable on any 1.8.9 runtime (Ornithe itself runs on modern Java).
rm -rf "$out_dir"
mkdir -p "$out_dir/classes"
"$javac" --release 8 -Xlint:-options -cp "$loader:$mixin:$mc_jar" -d "$out_dir/classes" $(find "$here/src" -name '*.java')
cp "$here/resources/fabric.mod.json" "$here/resources/aeroclicker-bridge.mixins.json" "$here/../../LICENSE" "$out_dir/classes/"
"$jar" --create --file "$out_dir/aeroclicker-bridge-ornithe-1.8.9-1.0.0.jar" -C "$out_dir/classes" .
rm -rf "$out_dir/classes"
echo "$out_dir/aeroclicker-bridge-ornithe-1.8.9-1.0.0.jar"
