// What Bazel's JVM was doing when it crashed in the emulation's psynch (ksyn_cvsignal, a queued waiter element with no
// thread): a ThreadPoolExecutor adding workers (Thread.start) while its tasks park and unpark and hand work to each
// other, for a long time in one JVM. Compiled anywhere (class files run on any JVM), run with the JVM in the root:
//   javac --release 21 JvmThreads.java && java JvmThreads 300      (seconds; prints its counts, exits 0; a crash is the failure)
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.locks.LockSupport;

public class JvmThreads {
	public static void main(String[] args) throws Exception {
		long seconds = args.length > 0 ? Long.parseLong(args[0]) : 120;
		long end = System.nanoTime() + seconds * 1_000_000_000L;
		AtomicLong tasks = new AtomicLong(), pools = new AtomicLong();
		Thread[] drivers = new Thread[4];
		for (int d = 0; d < drivers.length; d++) {
			drivers[d] = new Thread(() -> {
				while (System.nanoTime() < end) {
					// a pool whose workers come and go (Bazel's: a new pool per phase, keep-alive short)
					ThreadPoolExecutor pool = new ThreadPoolExecutor(0, 64, 5, TimeUnit.MILLISECONDS, new SynchronousQueue<>(),
						new ThreadPoolExecutor.CallerRunsPolicy());
					CountDownLatch done = new CountDownLatch(400);
					for (int i = 0; i < 400; i++) {
						final int n = i;
						pool.execute(() -> {
							if (n % 3 == 0) LockSupport.parkNanos(20_000);
							synchronized (JvmThreads.class) { tasks.incrementAndGet(); }
							done.countDown();
						});
					}
					try { done.await(); } catch (InterruptedException e) { return; }
					pool.shutdown();
					try { pool.awaitTermination(10, TimeUnit.SECONDS); } catch (InterruptedException e) { return; }
					pools.incrementAndGet();
				}
			});
			drivers[d].start();
		}
		for (Thread t : drivers) t.join();
		System.out.println(seconds + " s: " + pools.get() + " pools, " + tasks.get() + " tasks: no crash");
	}
}
