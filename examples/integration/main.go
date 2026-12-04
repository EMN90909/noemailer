// Go standard-library example.
package main
import ("bytes"; "fmt"; "net/http"; "os"; "io"; "time")
func main() {
    data := []byte("{\"draft_id\":\"request_1234567890\",\"sender\":\"agent@example.com\",\"to\":[\"recipient@example.net\"],\"subject\":\"Hello\",\"text\":\"Example\"}")
    req, err := http.NewRequest("POST","http://127.0.0.1:8780/v1/drafts",bytes.NewReader(data))
    if err != nil { panic(err) }
    req.Header.Set("Content-Type","application/json")
    req.Header.Set("Authorization","Bearer "+os.Getenv("NOEMAILER_API_TOKEN"))
    client := &http.Client{Timeout:15*time.Second,CheckRedirect:func(*http.Request,[]*http.Request)error{return http.ErrUseLastResponse}}
    r,err := client.Do(req)
    if err != nil { panic(err) }
    defer r.Body.Close()
    body,err := io.ReadAll(io.LimitReader(r.Body,1<<20))
    if err != nil { panic(err) }
    fmt.Println(r.Status,string(body))
    if r.StatusCode!=200 { os.Exit(1) }
}
