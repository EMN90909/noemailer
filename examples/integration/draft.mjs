// Node.js 18+ server-side example.
const response = await fetch("http://127.0.0.1:8780/v1/drafts", {
  method: "POST",
  headers: {"Content-Type":"application/json",
            Authorization:"Bearer " + process.env.NOEMAILER_API_TOKEN},
  body: JSON.stringify({draft_id:"request_1234567890", sender:"agent@example.com",
                        to:["recipient@example.net"], subject:"Hello", text:"Example"}),
  redirect:"error", signal:AbortSignal.timeout(15000)
});
const result = await response.json();
if (!response.ok) throw new Error(result.error?.code || "HTTP error");
console.log(result.data);
