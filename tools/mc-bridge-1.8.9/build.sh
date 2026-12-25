#!/bin/sh
# Builds the Forge 1.8.9 AeroClicker bridge mod without Gradle.
#
# The mod reaches Minecraft entirely through reflection (see StateExport.java) using the
# runtime class names and SRG member names Forge 1.8.9 exposes, so it needs no Minecraft jar
# and no remapping. The only classpath entry is the Forge universal jar (for @Mod and the FML
# event type). The result targets Java 8 bytecode, which is what the 1.8.9 instance runs on.
#
#   ./tools/mc-bridge-1.8.9/build.sh [output-dir]
#
# Overrides: FORGE_JAR, JAVAC, JAVA (runtime to use when javac is not installed).
set -e

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out_dir=${1:-"$here/build"}
javac=${JAVAC:-javac}
jar=${JAR:-$(dirname "$javac")/jar}
command -v "$jar" >/dev/null 2>&1 || jar=jar

# Some distributions install the JDK's modules but only the java/keytool launchers, so javac and
# jar are missing even though jdk.compiler and jdk.jartool are there (Void Linux is one). Run the
# compiler and the jar tool through those modules instead, so the jar can still be rebuilt.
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

forge=${FORGE_JAR:-$(ls -1 "$HOME/.local/share/PrismLauncher/libraries/net/minecraftforge/forge"/1.8.9-*/forge-1.8.9-*-universal.jar 2>/dev/null | sort -V | tail -n 1)}
[ -f "$forge" ] || { echo "build.sh: no Forge 1.8.9 universal jar (set FORGE_JAR)" >&2; exit 1; }

# Java 8 bytecode is required by Minecraft 1.8.9's Java 8 runtime.
rm -rf "$out_dir"
mkdir -p "$out_dir/classes"
"$javac" --release 8 -Xlint:-options -cp "$forge" -d "$out_dir/classes" $(find "$here/src" -name '*.java')
cp "$here/resources/mcmod.info" "$here/../../LICENSE" "$out_dir/classes/"
"$jar" --create --file "$out_dir/aeroclicker-bridge-1.8.9-1.0.0.jar" -C "$out_dir/classes" .
rm -rf "$out_dir/classes"
echo "$out_dir/aeroclicker-bridge-1.8.9-1.0.0.jar"
