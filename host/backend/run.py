"""Entry point for the backend server.

On Windows, asyncio defaults to ProactorEventLoop which does not implement
add_reader/add_writer. aiomqtt (paho underneath) requires SelectorEventLoop.
We explicitly create a SelectorEventLoop and run uvicorn inside it.
"""
import asyncio
import sys

import uvicorn


async def _serve():
    config = uvicorn.Config(
        "main:app",
        host="0.0.0.0",
        port=8000,
        reload=False,
        log_level="info",
    )
    server = uvicorn.Server(config)
    await server.serve()


if __name__ == "__main__":
    if sys.platform == "win32":
        loop = asyncio.SelectorEventLoop()
        asyncio.set_event_loop(loop)
        loop.run_until_complete(_serve())
        loop.close()
    else:
        asyncio.run(_serve())
