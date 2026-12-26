import { AfterViewChecked, Component, Input, OnInit, ElementRef, OnDestroy, ViewChild, HostListener } from '@angular/core';
import { FormBuilder, FormGroup, Validators } from '@angular/forms';
import { Subscription } from 'rxjs';
import { ToastrService } from 'ngx-toastr';
import { WebsocketService } from 'src/app/services/web-socket.service';
import { SystemApiService } from 'src/app/services/system.service';

@Component({
    selector: 'app-logs',
    templateUrl: './logs.component.html',
    styleUrl: './logs.component.scss',
    standalone: false
})
export class LogsComponent implements OnInit, OnDestroy, AfterViewChecked {
  public loadingLogs: boolean = false;

  public form!: FormGroup;

  public logs: { className: string, text: string }[] = [];

  private websocketSubscription?: Subscription;

  public stopScroll: boolean = false;
  private lastScrollHeight = -1;

  @ViewChild('scrollContainer') private scrollContainer!: ElementRef;


  @Input() uri = '';

  constructor(
    private fb: FormBuilder,
    private websocketService: WebsocketService,
    private systemApiService: SystemApiService,
    private toastr: ToastrService,
  ) {}

  ngOnInit(): void {
    this.subscribeLogs();

    this.form = this.fb.group({
      filter: ["", [Validators.required]]
    });
  }

  ngOnDestroy(): void {
    this.websocketSubscription?.unsubscribe();
    this.clearLogs();
  }

  private logBuffer: string = '';

  private subscribeLogs() {
    this.websocketSubscription = this.websocketService.ws$.subscribe({
        next: (val) => {
          this.logBuffer += val;

          // One frame may carry several complete lines, or a partial record.
          const lastNewline = this.logBuffer.lastIndexOf('\n');
          if (lastNewline < 0) {
            // Bound partial records even if the peer never sends a newline.
            this.logBuffer = this.logBuffer.slice(-512 * 1024);
            return;
          }
          const completeLines = this.logBuffer.slice(0, lastNewline + 1).split('\n');
          this.logBuffer = this.logBuffer.slice(lastNewline + 1);
          completeLines.pop();
          for (const line of completeLines) {
            const completeLine = line + '\n';

            const matches = completeLine.matchAll(/\[(\d+;\d+)m(.*?)(?=\[|\n|$)/g);
            let className = 'ansi-white'; // default color

            for (const match of matches) {
              const colorCode = match[1].split(';')[1];
              switch (colorCode) {
                case '31': className = 'ansi-red'; break;
                case '32': className = 'ansi-green'; break;
                case '33': className = 'ansi-yellow'; break;
                case '34': className = 'ansi-blue'; break;
                case '35': className = 'ansi-magenta'; break;
                case '36': className = 'ansi-cyan'; break;
                case '37': className = 'ansi-white'; break;
              }
            }

            // Get current filter value from form
            const currentFilter = this.form?.get('filter')?.value;

            if (!currentFilter || completeLine.includes(currentFilter)) {
              this.logs.push({ className: `max-w-full text-monospace ${className}`, text: completeLine });
            }

            if (this.logs.length > 256) {
              this.logs.shift();
            }
          }
        },
        error: (error) => {
          this.toastr.error("Error opening websocket connection");
        }
      })
  }

  public clearLogs() {
    this.logs.length = 0;
  }

  public downloadLogs() {
    this.loadingLogs = true;
    this.systemApiService.downloadLogs(this.uri).subscribe({
      next: (blob) => {
        const url = window.URL.createObjectURL(blob);
        const a = document.createElement('a');
        a.style.display = 'none';
        a.href = url;
        a.download = 'bitaxe-logs.txt';
        document.body.appendChild(a);
        a.click();
        a.remove();
        window.URL.revokeObjectURL(url);
        this.toastr.success("Logs downloaded successfully");
        this.loadingLogs = false;
      },
      error: (error) => {
        console.error('There was a problem with the log download:', error);
        this.toastr.error("Failed to download logs");
        this.loadingLogs = false;
      }
    });
  }

  ngAfterViewChecked(): void {
    if(this.stopScroll == true){
      return;
    }
    if (this.scrollContainer?.nativeElement != null) {
      const el = this.scrollContainer.nativeElement;
      if (el.scrollHeight !== this.lastScrollHeight) {
        this.lastScrollHeight = el.scrollHeight;
        el.scrollTo({ left: 0, top: el.scrollHeight, behavior: 'auto' });
      }
    }
  }

}
