# Multi-process shared memory coherency (v0.1)

Inspired, or doomed by I guess on ones' perspective, our mini 2
tries to answer a question on the implementation of the MPI'
shared memory API, how it can span multiple hosts, and how we can
use it in modern back-office architectures. 

The OpenMPI shared memory is an implemention of Partitioned Global 
Address Space (PGAS), or OpenSHMEM. 

Our research and investigation take us into distributed addresses 
(memory) and service fabrics. There are parallel to caches, but
we are not looking to recreate a service entities like MemCached, 
Redis, or Ignite rather we want to create distributed shared memory.  

Why not a cache? Cache services fall under a client-server model and 
uses a centralized communication design. A cache shares data
between one end point and another(s) data through a third-party
server, incurring latency (two hops vs directly, one hop), and 
memory pressure for translating data from transport to app formats. 
Rather what we are interested in is how PGAS' one-way communication, 
a client updates memory without the server receiving a message (ref 
PGAS docs). 

Can we do this? How practical is PGAS use in a service fabric or 
with lightweight communication frameworks, gPRC or Thrift 
environments?


## Approach(es)

Using an implemention of PGAS/OpenSHMEM and a non-json/web communication
package (e.g., gRPC, Thrift) explore the practical aspect of using PGAS 
along with remote procedures. 

There are several sources (e.g., gitHub) of OpenSHMEM code other than the 
OpenMPI project. In fact you cannot use OpenMPI for this effort. However, 
you can reverse engineer it or investigate functionality of MPI's 
implementation.

Like mini 1, delivery is a library (.a, .so) that you will test with a
number of test cases to understand practical applications of PGAS. What
types of application(s) do you need? How can you determine worth?


## Goals

Take-away skills and concepts: What do you get out of it?

   * Transferring concepts. Interpreting existing code, building anew 
     whilst accounting for corner cases and assumptions of the former 
     environment.
   * Creating a back-end communication stack. What goes into a stack 
     is deliberate. Dependency complexity verses bespoke. What
     will you do? 
   * Peer-based, no single point of failure design experiences.

Goal: A shared memory service layer tool for performance and scaling.
This is not a REST-tech or web sockets. Build a library (sub component) 
for services (processes). 

## Languages, tools, and help

Mini2 opens up the possibilities with a few restrictions. Consider this
effort as developing a backend feature that will be used by developers
to create capabilities. Your capabilities should imagine what other
developers would need to use your package (library).

Tools. Well when building a package or mini-stack, one must be careful of
the dependencies introduced for our mini, a smaller footprint and dependency 
chain is of highest priority (grade). Be careful what you choose to do.

Help. Obviously, we are starting with a code base, OpenMPI, that we cannot 
use so, how can this help us? Well, it is a blueprint of sorts. With thousands 
of invested developer and field hours, there is a wealth of information to 
extract. Concepts certainly. Actual code, unlikely. Consider what went into 
not only the features, but the error checking and rules.

Second, AI. Critical thinking is your greatest asset, don't let AI slop degrade
your skills. Use it when you get stuck.

Languages. Continuing with Python or C/C++ is unrestricted, however there are
a few that are not allowed:

   * OS locked, proprietary, languages like C# or Swift
   * Absolutely no Javascript or its derivatives
   * Same goes for Java
   * While not a language, no UX/UI stuff; it's not an app!
   * Solutions that use licensed software, again not a 
     language, but needed to be said.

Communication. Communication is going to be needed between processes. Consider
what this means. We will look at gRPC because we need something to teach with
however, there are other stacks to choose from (e.g., apache's). 

Third-party. Really a sub-part of communication. Because we are looking at 
peer-based solutions, we don't want to introduce a common on single point of
failure. For instance, messaqe queue (MQ) tech is out, do not use it. As are
databases (sql or nonsql), and cache-based solutions. Did these cross your mind 
as a solution?  If you did, good! Thinking about similarities of other systems
is important. Sadly, these are on the do not use list. Your team's management is
on a Not-Invented-Here kick because deployment footprint is critical for winning
the day.


## Environment

You will need to test and verify using two or more computers on a network. This 
can be achieved several ways.

   * Cloud-based testing. 
   * Networking your laptops. I will provide equipment 
     to allow you to create a local network. 

Note WiFi adhoc networks are not allowed. The only exception is a mobile network. 


## Considerations

   * What do you consider are key performance/adoption concepts? 
       * The criteria to measure? 
       * How do you normalize a problem to objectively (quantitatively) measure?
   * Scaling and veracity. How can you verify scaling? what does it mean to scale?
   * Cost of adoption/ownership? 
       * How easy is it for a developer to use your package?
       * Cost of change? Cost to sunset?
   * Multi-language support? If so, which ones?


## Deliverables

   * Code
   * Report, like mini 1. Be sure to have citations and justification of
     your design.
   * Presentation and demonstration. Continuing with the single slide 
     presentation, we are adding a live demonstrations, walk around to allow 
     teams to see and discuss what others have created. Kind of like a tech fair
     meets a code camp. Sell your work.


## References

There are a number of resources, presentations, papers, and implementations 
available to you. A small list to get you started is provided.

   * https://en.wikipedia.org/wiki/Partitioned_global_address_space
   * OpenSHMEM
   * https://github.com/Sandia-OpenSHMEM/SOS
   * https://docs.open-mpi.org/en/main/man-openshmem/man3/OpenSHMEM.3.html
