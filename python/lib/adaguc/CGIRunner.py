"""
This Python script runs CGI scripts without an webserver.
Created by Maarten Plieger, KNMI -  2021-09-01
"""

import asyncio
import os
import re
import sys
from asyncio.subprocess import Process
from subprocess import PIPE
from typing import NamedTuple

from adaguc.fork_settings import (
    FORK_EXIT_STATUS_BYTES,
    FORK_EXIT_STATUS_MARKER,
    FORK_EXIT_TRAILER_BYTES,
    MAX_FORK_REQUEST_BYTES,
    get_fork_socket_path,
    is_fork_enabled,
)

HTTP_STATUSCODE_404_NOT_FOUND = 32  # Must be the same as in Definitions.h
HTTP_STATUSCODE_422_UNPROCESSABLE_ENTITY = 33  # Must be the same as in Definitions.h
HTTP_STATUSCODE_500_TIMEOUT = 34  # Not defined in C++, is generated from this file
HTTP_STATUSCODE_400_BAD_REQUEST = 35  # Not defined in C++, is generated from this file
SCAN_EXITCODE_FILENOMATCH = 64  #  File is available but does not match any of the available datasets
SCAN_EXITCODE_DATASETNOEXIST = 65  # The reason for this status code is that the dataset configuration file does not exist.
SCAN_EXITCODE_SCANERROR = 66  #  An error occured during scanning
SCAN_EXITCODE_FILENOEXIST = 67  # The file does not exist on the file system
SCAN_EXITCODE_FILENOMATCH_ISDELETED = 68  #  File does not match any of the available datasets and is deleted
SCAN_EXITCODE_TIMEOUT = 124  # The process timed out


ADAGUC_NUMPARALLELPROCESSES = int(os.getenv("ADAGUC_NUMPARALLELPROCESSES", "4"))
# At least two, to allow for a layer metadata update. Also limits how many responses are brotli compressed in worker threads.
MAX_PARALLEL_PROCESSES = max(ADAGUC_NUMPARALLELPROCESSES, 2)
sem = asyncio.Semaphore(MAX_PARALLEL_PROCESSES)

ON_POSIX = "posix" in sys.builtin_module_names

MAX_PROC_TIMEOUT = int(os.getenv("ADAGUC_MAX_PROC_TIMEOUT", "60"))
MAX_COMMAND_TIMEOUT = int(os.getenv("ADAGUC_MAX_COMMAND_TIMEOUT", "300"))


class AdagucResponse(NamedTuple):
    status_code: int
    process_output: bytes | None
    process_error: bytes


async def wait_socket_communicate(url: str, env: dict[str, str], timeout: float | None) -> AdagucResponse:
    """
    Call `socket_communicate` with a timeout.

    If communication with the fork server exceeds `timeout`, a timeout response is returned to the client.
    Any running child process will be cleaned up by the fork server itself.
    """

    try:
        resp = await asyncio.wait_for(socket_communicate(url, env), timeout=timeout)
    except asyncio.exceptions.TimeoutError:
        return AdagucResponse(status_code=HTTP_STATUSCODE_500_TIMEOUT, process_output=None, process_error=b"")
    except ConnectionRefusedError:
        raise Exception("Failed to communicate over unix socket!")
    return resp


async def socket_communicate(url: str, env: dict[str, str]) -> AdagucResponse:
    """
    Send a request to the ADAGUC fork server through a Unix socket.

    Environment variables required for request handling are serialized and written to the socket.
    The response contains the normal ADAGUC output, followed by FORK_EXIT_STATUS_MARKER and a 4-byte exit status appended by the fork server.
    """

    data = [
        f"ADAGUC_LOGFILE={env.get('ADAGUC_LOGFILE', '')}",
        f"SCRIPT_NAME={env.get('SCRIPT_NAME', '')}",
        f"REQUEST_URI={env.get('REQUEST_URI', '')}",
        f"ADAGUC_ONLINERESOURCE={env.get('ADAGUC_ONLINERESOURCE', '')}",
        f"QUERY_STRING={url if url else ''}",
    ]

    # Reject call if any environment variable contains \n
    if any("\n" in value for value in data):
        return AdagucResponse(status_code=HTTP_STATUSCODE_400_BAD_REQUEST, process_output=None, process_error=b"")

    # Reject call if message > MAX_FORK_REQUEST_BYTES
    message = "\n".join(data)
    message_bytes = message.encode()
    if len(message_bytes) > MAX_FORK_REQUEST_BYTES:
        process_error = f"Request too large: {len(message_bytes)} bytes, maximum is {MAX_FORK_REQUEST_BYTES}".encode()
        return AdagucResponse(status_code=HTTP_STATUSCODE_400_BAD_REQUEST, process_output=None, process_error=process_error)

    reader, writer = await asyncio.open_unix_connection(get_fork_socket_path())

    try:
        writer.write(message_bytes)
        await writer.drain()
        # Signals the end of the request, the fork server reads until this end of stream
        writer.write_eof()

        process_output = await reader.read()
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except OSError:
            pass

    # The response ends with the marker and the 4-byte exit status. Without the marker the connection was closed before the fork
    # server wrote the status, for example because it was restarted while the child was running: the response is incomplete.
    if len(process_output) < FORK_EXIT_TRAILER_BYTES or process_output[-FORK_EXIT_TRAILER_BYTES:-FORK_EXIT_STATUS_BYTES] != FORK_EXIT_STATUS_MARKER:
        raise RuntimeError("Invalid response from ADAGUC fork server: missing exit status")

    # The status is negative when the child was killed by a signal
    status_code = int.from_bytes(process_output[-FORK_EXIT_STATUS_BYTES:], sys.byteorder, signed=True)
    process_output = process_output[:-FORK_EXIT_TRAILER_BYTES]
    return AdagucResponse(status_code=status_code, process_output=process_output, process_error=b"")


async def wait_process_communicate(cmds: list[str], localenv: dict[str, str], timeout: float | None) -> AdagucResponse:
    """
    Spawn an adagucserver process and wait for completion with a timeout.

    If the process does not finish within `timeout`, it is terminated and a timeout response is returned.
    """

    # Keep process creation in this scope so the timeout handler can terminate it.
    process = await asyncio.create_subprocess_exec(*cmds, stdout=PIPE, stderr=PIPE, env=localenv, close_fds=ON_POSIX)

    try:
        resp = await asyncio.wait_for(process_communicate(process), timeout=timeout)
    except asyncio.exceptions.TimeoutError:
        process.kill()
        await process.communicate()
        return AdagucResponse(
            status_code=HTTP_STATUSCODE_500_TIMEOUT, process_output=None, process_error=b"Adaguc server process timed out"
        )
    return resp


async def process_communicate(process: Process) -> AdagucResponse:
    """
    Wait for a subprocess to finish and collect its output.

    The process stdout is returned as the response body, and the subprocess exit code is returned as the status code.
    """

    process_output, process_error = await process.communicate()
    status = process.returncode
    if status is None:
        status = await process.wait()

    return AdagucResponse(status_code=status, process_output=process_output, process_error=process_error)


class CGIRunner:
    """
    Run the CGI script with specified URL and environment. Stdout is captured and put in a BytesIO object provided in output
    """

    async def run(
        self,
        cmds: list[str],
        url: str,
        env: dict = {},
        path: str | None = None,
        isCGI: bool = True,
        timeout: int | None = None,
    ) -> tuple[int, list[str], bytes | None, bytes]:
        localenv = {}
        if url != None:
            localenv["QUERY_STRING"] = url
        else:
            localenv["QUERY_STRING"] = ""
        if path != None:
            localenv["SCRIPT_NAME"] = "/myscriptname"
            # SCRIPT_NAME [/cgi-bin/autoresource.cgi], REQUEST_URI [/cgi-bin/autoresource.cgi/opendap/clipc/combinetest/wcs_nc2.nc.das]
            localenv["REQUEST_URI"] = "/myscriptname/" + path
        localenv.update(env)

        # Command-style calls, such as `--updatelayermetadata`, always use a subprocess and may run much longer than web requests.
        is_command = len(cmds) > 1
        use_fork = is_fork_enabled() and not is_command
        if timeout is None:
            timeout = MAX_COMMAND_TIMEOUT if is_command else MAX_PROC_TIMEOUT

        async with sem:
            if use_fork:
                response = await wait_socket_communicate(url, localenv, timeout=timeout)
            else:
                response = await wait_process_communicate(cmds, localenv, timeout=timeout)

            if response.status_code == HTTP_STATUSCODE_500_TIMEOUT:
                return HTTP_STATUSCODE_500_TIMEOUT, [], None, b"Adaguc server processs timed out"
            elif response.status_code == HTTP_STATUSCODE_400_BAD_REQUEST:
                return HTTP_STATUSCODE_400_BAD_REQUEST, [], None, response.process_error or b"Adaguc server processs could not handle request"

        process_output = response.process_output
        process_error = response.process_error
        status = response.status_code

        # Split headers from body using a regex
        headersEndAt = -2
        headers = ""
        if isCGI == True:
            pattern = re.compile(b"\x0a\x0a")
            search = pattern.search(process_output)
            if search:
                headersEndAt = search.start()
                headers = (process_output[0 : headersEndAt - 1]).decode()
            else:
                return 1, [], None, b"Error: No headers found in response from adaguc-server application, status was %d" % status

        body = process_output[headersEndAt + 2 :]
        headersList = headers.split("\r\n")
        return status, [s for s in headersList if s != "\n" and ":" in s], process_error, body
