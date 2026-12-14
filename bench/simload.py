import asyncio
import aiohttp
import argparse
import time
import statistics
from collections import Counter


class Benchmark:
    def __init__(self):
        self.latencies = []
        self.ttfb = []
        self.statuses = Counter()
        self.errors = Counter()
        self.completed = 0
        self.started_at: float = 0.0
        self.finished_at: float = 0.0

    async def worker(self, session, url, deadline):
        while time.perf_counter() < deadline:
            start = time.perf_counter()

            try:
                async with session.get(url) as response:
                    headers_received = time.perf_counter()
                    await response.read()
                    end = time.perf_counter()

                    self.latencies.append((end - start) * 1000)
                    self.ttfb.append(
                        (headers_received - start) * 1000
                    )

                    self.statuses[response.status] += 1
                    self.completed += 1

            except asyncio.TimeoutError:
                self.errors["timeout"] += 1

            except aiohttp.ClientError as e:
                self.errors[type(e).__name__] += 1

    @staticmethod
    def percentile(values, p):
        if not values:
            return 0

        values = sorted(values)
        index = (len(values) - 1) * p
        lower = int(index)
        upper = min(lower + 1, len(values) - 1)

        return values[lower] + (
            values[upper] - values[lower]
        ) * (index - lower)

    def report(self):
        elapsed = self.finished_at - self.started_at

        print("\n========== BENCHMARK ==========")
        print(f"Duration: {elapsed:.2f}s")
        print(f"Completed: {self.completed}")
        print(f"RPS: {self.completed / elapsed:.2f}")

        for name, values in [
            ("Latency", self.latencies),
            ("TTFB", self.ttfb)
        ]:
            if not values:
                continue

            print(f"\n{name} (ms)")
            print(f"Mean: {statistics.mean(values):.2f}")
            print(f"p50:  {self.percentile(values, 0.50):.2f}")
            print(f"p90:  {self.percentile(values, 0.90):.2f}")
            print(f"p95:  {self.percentile(values, 0.95):.2f}")
            print(f"p99:  {self.percentile(values, 0.99):.2f}")
            print(f"Max:  {max(values):.2f}")

        print("\nHTTP Statuses:", dict(self.statuses))
        print("Errors:", dict(self.errors))


async def run(url, concurrency, duration):
    benchmark = Benchmark()

    timeout = aiohttp.ClientTimeout(
        total=10,
        connect=3,
        sock_read=8
    )

    connector = aiohttp.TCPConnector(
        limit=concurrency,
        limit_per_host=concurrency,
        keepalive_timeout=30
    )

    async with aiohttp.ClientSession(
        connector=connector,
        timeout=timeout
    ) as session:

        benchmark.started_at = time.perf_counter()
        deadline = benchmark.started_at + duration

        workers = [
            asyncio.create_task(
                benchmark.worker(session, url, deadline)
            )
            for _ in range(concurrency)
        ]

        await asyncio.gather(*workers)

        benchmark.finished_at = time.perf_counter()

    benchmark.report()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()

    parser.add_argument("--url", required=True)
    parser.add_argument("--concurrency", type=int, default=100)
    parser.add_argument("--duration", type=int, default=30)

    args = parser.parse_args()

    asyncio.run(
        run(args.url, args.concurrency, args.duration)
    )
