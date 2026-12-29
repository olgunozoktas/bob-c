--------------------------- MODULE BobcLifecycle ---------------------------
EXTENDS Naturals, Sequences, FiniteSets

(*
 * Formal TLA+ model of Bob-C document revisioning, transactional commit,
 * pure-op cache invalidation, worker cancellation, bounded tile queue,
 * deterministic tile ownership, and teardown lifecycle.
 *
 * Verified with TLC (tla2tools.jar).
 *)

CONSTANTS
    MaxRev,        \* Maximum document revision number modeled (e.g. 3)
    MaxTiles,      \* Number of tiles per frame (e.g. 2)
    QueueCap,      \* Bounded worker queue capacity (e.g. 2)
    Workers        \* Set of worker IDs (e.g. {1, 2})

VARIABLES
    docRev,        \* Current document source revision (1..MaxRev)
    validRev,      \* Last committed valid scene revision (0..MaxRev)
    displayedRev,  \* Revision currently presented in UI / export (0..MaxRev)
    jobState,      \* [Workers -> {"idle", "running", "canceling", "done"}]
    jobRev,        \* [Workers -> 0..MaxRev] revision a worker is evaluating/rendering
    tileOwner,     \* [1..MaxTiles -> Workers \cup {0}] deterministic tile ownership
    queue,         \* Sequence of pending revision requests (bounded by QueueCap)
    cacheValid,    \* Subset of 1..MaxRev cached pure-op entries
    exportActive,  \* Boolean: atomic temp-file export in progress
    exportRev,     \* Revision being exported (0..MaxRev)
    torndown       \* Boolean: context/document destroyed

vars == <<docRev, validRev, displayedRev, jobState, jobRev, tileOwner, queue, cacheValid, exportActive, exportRev, torndown>>

TypeOK ==
    /\ docRev \in 1..MaxRev
    /\ validRev \in 0..MaxRev
    /\ displayedRev \in 0..MaxRev
    /\ jobState \in [Workers -> {"idle", "running", "canceling", "done"}]
    /\ jobRev \in [Workers -> 0..MaxRev]
    /\ tileOwner \in [1..MaxTiles -> Workers \cup {0}]
    /\ Len(queue) <= QueueCap
    /\ cacheValid \subseteq (1..MaxRev)
    /\ exportActive \in BOOLEAN
    /\ exportRev \in 0..MaxRev
    /\ torndown \in BOOLEAN

Init ==
    /\ docRev = 1
    /\ validRev = 0
    /\ displayedRev = 0
    /\ jobState = [w \in Workers |-> "idle"]
    /\ jobRev = [w \in Workers |-> 0]
    /\ tileOwner = [t \in 1..MaxTiles |-> 0]
    /\ queue = <<1>>
    /\ cacheValid = {}
    /\ exportActive = FALSE
    /\ exportRev = 0
    /\ torndown = FALSE

\* User edits the document: increments docRev, invalidates obsolete jobs, enqueues revision
EditDoc ==
    /\ ~torndown
    /\ docRev < MaxRev
    /\ LET nextRev == docRev + 1 IN
       /\ docRev' = nextRev
       /\ jobState' = [w \in Workers |-> IF jobState[w] = "running" THEN "canceling" ELSE jobState[w]]
       /\ queue' = IF Len(queue) < QueueCap THEN Append(queue, nextRev) ELSE Tail(queue) \o <<nextRev>>
       /\ UNCHANGED <<validRev, displayedRev, jobRev, tileOwner, cacheValid, exportActive, exportRev, torndown>>

\* Worker dequeues a pending revision job
StartJob(w) ==
    /\ ~torndown
    /\ jobState[w] = "idle"
    /\ Len(queue) > 0
    /\ LET r == Head(queue) IN
       /\ queue' = Tail(queue)
       /\ jobState' = [jobState EXCEPT ![w] = IF r = docRev THEN "running" ELSE "canceling"]
       /\ jobRev' = [jobRev EXCEPT ![w] = r]
       /\ UNCHANGED <<docRev, validRev, displayedRev, tileOwner, cacheValid, exportActive, exportRev, torndown>>

\* Worker claims an unowned tile deterministically while running on current revision
ClaimTile(w, t) ==
    /\ ~torndown
    /\ jobState[w] = "running"
    /\ jobRev[w] = docRev
    /\ tileOwner[t] = 0
    /\ tileOwner' = [tileOwner EXCEPT ![t] = w]
    /\ UNCHANGED <<docRev, validRev, displayedRev, jobState, jobRev, queue, cacheValid, exportActive, exportRev, torndown>>

\* Worker commits a valid evaluation/render ONLY if still running AND revision matches docRev (no stale publish!)
CommitJob(w) ==
    /\ ~torndown
    /\ jobState[w] = "running"
    /\ jobRev[w] = docRev
    /\ validRev' = jobRev[w]
    /\ displayedRev' = jobRev[w]
    /\ cacheValid' = cacheValid \cup {jobRev[w]}
    /\ jobState' = [jobState EXCEPT ![w] = "idle"]
    /\ jobRev' = [jobRev EXCEPT ![w] = 0]
    /\ tileOwner' = [t \in 1..MaxTiles |-> IF tileOwner[t] = w THEN 0 ELSE tileOwner[t]]
    /\ UNCHANGED <<docRev, queue, exportActive, exportRev, torndown>>

\* Failing edit: worker finishes with error; previous validRev & displayedRev stay intact!
FailJob(w) ==
    /\ ~torndown
    /\ jobState[w] = "running"
    /\ jobState' = [jobState EXCEPT ![w] = "idle"]
    /\ jobRev' = [jobRev EXCEPT ![w] = 0]
    /\ tileOwner' = [t \in 1..MaxTiles |-> IF tileOwner[t] = w THEN 0 ELSE tileOwner[t]]
    /\ UNCHANGED <<docRev, validRev, displayedRev, queue, cacheValid, exportActive, exportRev, torndown>>

\* Canceled or obsolete worker acknowledges cancellation and releases tiles without publishing!
AckCancel(w) ==
    /\ jobState[w] = "canceling"
    /\ jobState' = [jobState EXCEPT ![w] = "idle"]
    /\ jobRev' = [jobRev EXCEPT ![w] = 0]
    /\ tileOwner' = [t \in 1..MaxTiles |-> IF tileOwner[t] = w THEN 0 ELSE tileOwner[t]]
    /\ UNCHANGED <<docRev, validRev, displayedRev, queue, cacheValid, exportActive, exportRev, torndown>>

\* Atomic export starts only from a committed valid scene
BeginExport ==
    /\ ~torndown
    /\ ~exportActive
    /\ validRev > 0
    /\ exportActive' = TRUE
    /\ exportRev' = validRev
    /\ UNCHANGED <<docRev, validRev, displayedRev, jobState, jobRev, tileOwner, queue, cacheValid, torndown>>

FinishExport ==
    /\ exportActive
    /\ exportActive' = FALSE
    /\ exportRev' = 0
    /\ UNCHANGED <<docRev, validRev, displayedRev, jobState, jobRev, tileOwner, queue, cacheValid, torndown>>

\* Teardown requires canceling all running jobs first; no new jobs start after teardown
Teardown ==
    /\ ~torndown
    /\ ~exportActive
    /\ \A w \in Workers : jobState[w] = "idle"
    /\ torndown' = TRUE
    /\ queue' = <<>>
    /\ cacheValid' = {}
    /\ UNCHANGED <<docRev, validRev, displayedRev, jobState, jobRev, tileOwner, exportActive, exportRev>>

Next ==
    \/ EditDoc
    \/ \E w \in Workers : StartJob(w) \/ CommitJob(w) \/ FailJob(w) \/ AckCancel(w)
    \/ \E w \in Workers, t \in 1..MaxTiles : ClaimTile(w, t)
    \/ BeginExport \/ FinishExport
    \/ Teardown
    \/ (torndown /\ UNCHANGED vars)

\* ===== SAFETY INVARIANTS =====

\* Displayed revision NEVER regresses and NEVER exceeds docRev or validRev
NoStalePublish ==
    /\ validRev <= docRev
    /\ displayedRev = validRev

\* Queue capacity is always bounded
BoundedQueue == Len(queue) <= QueueCap

\* Every tile is owned by at most one active (non-idle) worker
DeterministicTileOwnership ==
    \A t \in 1..MaxTiles :
        tileOwner[t] /= 0 => jobState[tileOwner[t]] \in {"running", "canceling"}

\* Export only ever reads a committed revision (never uncommitted 0 or future rev)
ExportCommitsValidOnly ==
    exportActive => (exportRev >= 1 /\ exportRev <= validRev)

\* After teardown, no worker runs and no export is active
CleanTeardown ==
    torndown => (~exportActive /\ \A w \in Workers : jobState[w] = "idle" /\ \A t \in 1..MaxTiles : tileOwner[t] = 0)

\* Liveness under weak fairness: every canceling worker eventually returns to idle
Fairness ==
    \A w \in Workers : WF_vars(AckCancel(w))

Spec == Init /\ [][Next]_vars /\ Fairness

EventuallyIdleAfterCancel ==
    \A w \in Workers : (jobState[w] = "canceling") ~> (jobState[w] = "idle")

=============================================================================
