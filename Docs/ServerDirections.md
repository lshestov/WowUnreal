# Which packet directions affect players?

Snapshot for Windows build 12340, client `9d67b3786ba2` and AzerothCore `4c60fb82dcf3`. The [previous review](ProtocolReadback.md) recorded 893 direction and opcode pairs. This follow-up classifies the 177 remaining pairs, comprising 174 without a static path, two event-only cases and one QA case. It retains this historical sample even as the client changes. A direction can represent a service, a prerequisite or a different way to perform an existing action.

| Server behavior | Requests | Incoming |
| --- | ---: | ---: |
| Player action | 5 | 4 |
| Conditional player action | 63 | 61 |
| Alternative request for an existing action | 11 | 0 |
| Separate service or character selection action | 6 | 5 |
| Configuration-dependent | 2 | 1 |
| Privileged | 2 | 1 |
| No corresponding gameplay effect | 10 | 0 |
| Placeholder response | 1 | 1 |
| No caller found for the sender | 0 | 2 |
| Reachability unresolved | 1 | 1 |
| **Total** | **101** | **76** |

All 101 request handlers were found at this server revision. Ninety-three require a logged-in player, eight an authenticated session. For an incoming packet, the session registration status for a corresponding client request does not establish that the server ever sends the response. The report records writer candidates separately and links [specific server checks](../Scripts/Verification/ProtocolReview/source-checks.tsv) to each direction where a second check was needed. A source location alone cannot establish a live effect.

## Priorities

The [review table](../Scripts/Verification/ProtocolReview/review.tsv) records player impact and prerequisites. The first 30 directions cover four related features. Another 80 are second priority and 48 are third priority. Keep the 19 remaining cases on hold until there is evidence of a supported player action.

| First group | Directions | Acceptance |
| --- | ---: | --- |
| Calendar | 19 | Start with two disposable players. Check that the guest can answer an invitation, the owner sees it after a fresh login, then both event and invitation disappear. Check editing, copy, signup, moderator roles and permission errors separately. |
| Guild bank | 7 | Prove access and read actual tab contents and permissions before moving an item or funds. The existing list metadata reader falls outside the 177. Reopen the tab to verify the server state. |
| Group quest confirmation | 2 | Use eligible nearby party members on a party-accept quest such as 219. Distinguish accept and decline, leaving the group, out-of-range and ineligible characters from ordinary quest sharing. |
| Instance lock confirmation | 2 | Use a disposable saved raid. Check consent, refusal and timeout against the actual binding. Keep random group finder restrictions separate. |

## Repeat the source review

Run from the workspace with the paired server sources and Python 3.10 or later. [The classifier](../Scripts/Verification/ProtocolReview/Classify-ServerDirections.py) validates the baseline identities, registration rows, handler definitions, candidate send sites and named server checks. It rejects duplicate or missing annotations. The frozen inputs contain no session data. The registry comparisons use exact file hashes.

```powershell
$audit = 'src/WowUnreal/Scripts/Verification/ProtocolReview'
python "$audit/Classify-ServerDirections.py" --directions "$audit/baseline-directions.json" --inventory "$audit/baseline-inventory.json" --server-root src/azerothcore-wotlk --output 'classification.json'
```

The compact inventory includes 173 distinct opcodes. Four occur in both directions. During the audit, the full and compact inputs gave byte-identical results. Tests with repeated annotations or a changed source check failed before writing a report. Use [the inventory tool](../Scripts/Verification/Inventory-WorldOpcodes.py) to measure current code separately. New routes need evidence of field layout, server behavior and visible results.
