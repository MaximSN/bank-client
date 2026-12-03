FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates cmake g++ make pkg-config libsqlite3-dev libssl-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel 2
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates git cmake g++ make pkg-config libjson-c-dev libwebsockets-dev libuv1-dev && rm -rf /var/lib/apt/lists/* && git clone --branch 1.7.7 --depth 1 https://github.com/tsl0922/ttyd.git /tmp/ttyd && cmake -S /tmp/ttyd -B /tmp/ttyd/build -DCMAKE_BUILD_TYPE=Release && cmake --build /tmp/ttyd/build --parallel 2

FROM debian:bookworm-slim AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends libsqlite3-0 libssl3 libstdc++6 libgcc-s1 libwebsockets17 libwebsockets-evlib-uv libjson-c5 libuv1 libcap2 zlib1g ca-certificates && rm -rf /var/lib/apt/lists/* && useradd --system --uid 10001 --create-home bankclient
WORKDIR /app
COPY --from=build /src/build/bank-client /usr/local/bin/bank-client
COPY --from=build /tmp/ttyd/build/ttyd /usr/local/bin/ttyd
RUN mkdir -p /app/data && chown -R bankclient:bankclient /app/data
USER bankclient
EXPOSE 8080
VOLUME ["/app/data"]
ENTRYPOINT ["/usr/local/bin/ttyd", "--port", "8080", "--writable", "--check-origin", "--max-clients", "1", "/usr/local/bin/bank-client", "--config", "/app/bank-client.ini"]
