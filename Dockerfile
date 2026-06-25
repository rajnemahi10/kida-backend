FROM python:3.11-slim

RUN apt-get update && apt-get install -y \
    curl \
    git \
    g++ \
    unzip \
    zip \
    pkg-config \
    ca-certificates \
 && rm -rf /var/lib/apt/lists/*

RUN curl -L https://github.com/bazelbuild/bazelisk/releases/download/v1.25.0/bazelisk-linux-amd64 -o /usr/local/bin/bazel \
 && chmod +x /usr/local/bin/bazel

WORKDIR /app/dds
COPY . /app

RUN bazel build //examples:puzzle_engine_tool

ENV PYTHONUNBUFFERED=1

CMD ["/bin/sh", "-c", "python3 /app/dds/web/puzzle_gui_server.py --host 0.0.0.0 --port ${PORT:-10000} --tool /app/dds/bazel-bin/examples/puzzle_engine_tool"]