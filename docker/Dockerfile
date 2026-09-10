FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ make \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Makefile ./Makefile
COPY include ./include
COPY src ./src
COPY client ./client
RUN make

FROM ubuntu:24.04
RUN useradd -m -u 10001 novacache
WORKDIR /app
COPY --from=build /src/bin/novacache_server /app/novacache_server
COPY --from=build /src/bin/novacache_cli /app/novacache_cli
RUN mkdir -p /app/data && chown novacache:novacache /app/data
USER novacache
EXPOSE 6390
ENTRYPOINT ["/app/novacache_server"]
