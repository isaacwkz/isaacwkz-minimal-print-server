variable "HOME" {
    default = "$HOME"
}

variable "CACHE" {
    default = "${HOME}/tmp"
}

variable "DEST" {
    default = "./"
}

group "default" {
    targets = [
        "server",
    ]
}

target "server" {
    dockerfile = "docker/Dockerfile.server"
    cache-from = ["type=local,src=${CACHE}/server-cache"]
    cache-to   = ["type=local,mode=max,dest=${CACHE}/server-cache"]
    output     = ["${DEST}/output/print-server"]
}