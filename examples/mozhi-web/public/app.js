// Browser-side helper for the Mozhi Web example.
// Server-side logic lives in main.mz and runs in the Mozhi interpreter;
// this file only talks to the JSON API from the browser.
(function () {
    "use strict";

    var form = document.getElementById("note-form");
    if (form) {
        form.addEventListener("submit", function (ev) {
            ev.preventDefault();
            var title = form.elements["title"].value.trim();
            var body = form.elements["body"].value.trim();
            fetch("/api/notes", {
                method: "POST",
                headers: { "Content-Type": "application/json" },
                body: JSON.stringify({ title: title, body: body })
            }).then(function (r) {
                if (r.ok) window.location.reload();
            });
        });
    }

    document.querySelectorAll("button.delete").forEach(function (btn) {
        btn.addEventListener("click", function () {
            fetch("/api/notes/" + btn.dataset.id, { method: "DELETE" }).then(function () {
                window.location.reload();
            });
        });
    });

    // Health-check ping logged to the console as a demo
    fetch("/api/health").then(function (r) { return r.json(); }).then(function (h) {
        console.log("Mozhi says:", h.status, "(" + h.language + ")");
    });
})();
