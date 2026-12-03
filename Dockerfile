FROM ubuntu:24.04
ARG WT_REF=develop
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq cmake ninja-build gcc g++ python3 python3-dev git ca-certificates zlib1g-dev > /dev/null
RUN git clone -q --filter=blob:none https://github.com/wiredtiger/wiredtiger.git /wiredtiger \
 && git -C /wiredtiger checkout -q "$WT_REF" \
 && cmake -S /wiredtiger -B /wiredtiger/build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DENABLE_PYTHON=0 -DHAVE_UNITTEST=0 -DENABLE_STRICT=0 > /dev/null \
 && ninja -C /wiredtiger/build libwiredtiger.so > /dev/null
COPY evict_soon_stuck.c /repro/
RUN gcc -O1 -Wall -o /repro/evict_soon_stuck /repro/evict_soon_stuck.c -I/wiredtiger/build/include \
    -L/wiredtiger/build -lwiredtiger -Wl,-rpath,/wiredtiger/build
WORKDIR /tmp
ENTRYPOINT ["sh", "-c", "mkdir -p home && exec /repro/evict_soon_stuck home \"$@\"", "--"]
