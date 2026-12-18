FROM ubuntu:24.04
RUN apt-get update && apt-get install -y sudo
COPY install-linux-deps.sh /tmp/
RUN bash /tmp/install-linux-deps.sh --no-prime-server
RUN apt-get install -y ninja-build python3-docopt
