FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates cmake g++ make pkg-config libsqlite3-dev libssl-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --parallel 2
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates git cmake g++ make pkg-config libjson-c-dev libwebsockets-dev libuv1-dev && rm -rf /var/lib/apt/lists/* && git clone --branch 1.7.7 --depth 1 https://github.com/tsl0922/ttyd.git /tmp/ttyd && cmake -S /tmp/ttyd -B /tmp/ttyd/build -DCMAKE_BUILD_TYPE=Release && cmake --build /tmp/ttyd/build --parallel 2

FROM debian:bookworm-slim AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends libsqlite3-0 libssl3 libstdc++6 libgcc-s1 libwebsockets17 libwebsockets-evlib-uv libjson-c5 libuv1 libcap2 zlib1g ca-certificates python3 python3-venv && rm -rf /var/lib/apt/lists/* && python3 -m venv /opt/sqlite-web && /opt/sqlite-web/bin/pip install --no-cache-dir sqlite-web==0.8.2 && useradd --system --uid 10001 --create-home bankclient
WORKDIR /app
COPY --from=build /src/build/bank-client /usr/local/bin/bank-client
COPY --from=build /src/build/bank-client-db-migrate /usr/local/bin/bank-client-db-migrate
COPY --from=build /tmp/ttyd/build/ttyd /usr/local/bin/ttyd
COPY start-services.sh /usr/local/bin/start-services.sh
COPY terminal-menu.sh /usr/local/bin/terminal-menu.sh
RUN chmod 755 /usr/local/bin/start-services.sh /usr/local/bin/terminal-menu.sh && mkdir -p /app/data && chown -R bankclient:bankclient /app/data
USER bankclient
EXPOSE 8080 8083
VOLUME ["/app/data"]
ENTRYPOINT ["/usr/local/bin/start-services.sh"]
CMD ["/usr/local/bin/bank-client", "--config", "/app/bank-client.ini"]
