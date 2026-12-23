# In the folder: ola.c and the package of the SDK, open, in ./sdk (tar xzf thingface-sdk-*-linux-*.tar.gz && mv thingface-sdk-*/ sdk)
FROM debian:bookworm-slim AS build
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends gcc libc6-dev
COPY sdk /sdk
COPY ola.c /
RUN gcc -O2 -I/sdk/include /ola.c -L/sdk/lib -ldevui -Wl,-rpath,/usr/local/lib -o /ola

FROM debian:bookworm-slim
# only for devui_file_send: the storage's certificate is checked by the system's roots
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends ca-certificates && rm -rf /var/lib/apt/lists/*
COPY --from=build /sdk/lib/ /usr/local/lib/
COPY --from=build /ola /usr/local/bin/ola
RUN useradd --system --uid 10001 ola && mkdir /dados && chown ola /dados
USER ola
VOLUME /dados
STOPSIGNAL SIGTERM
ENTRYPOINT ["/usr/local/bin/ola", "/dados"]
