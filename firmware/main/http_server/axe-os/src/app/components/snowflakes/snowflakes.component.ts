import { AfterViewInit, Component, ElementRef, OnDestroy, OnInit, ViewChild } from '@angular/core';

@Component({
    selector: 'app-snowflakes',
    templateUrl: './snowflakes.component.html',
    styleUrls: ['./snowflakes.component.scss'],
    standalone: false
})
export class SnowflakesComponent implements OnInit, AfterViewInit, OnDestroy {
  @ViewChild('container', { static: true }) containerRef!: ElementRef<HTMLDivElement>;

  public showSnowflakes = false;
  private intervalId?: number;
  private containerEl?: HTMLDivElement;
  private motion?: MediaQueryList;
  private cleanup = new Set<number>();
  private refresh = () => {
    if (document.hidden || this.motion?.matches || !this.isDateInRange(11, 24, 11, 26)) this.stopSnow();
    else if (this.intervalId === undefined) this.startSnow();
  };

  ngOnInit(): void {
    // Configuration: Set the date range for snowflakes
    // Month is 0-indexed (0 = January, 11 = December)
    const startMonth = 11;
    const startDay = 24;
    const endMonth = 11;
    const endDay = 26;

    this.showSnowflakes = this.isDateInRange(startMonth, startDay, endMonth, endDay);
  }

  private isDateInRange(startMonth: number, startDay: number, endMonth: number, endDay: number): boolean {
    const today = new Date();
    const currentMonth = today.getMonth();
    const currentDay = today.getDate();

    const current = currentMonth * 100 + currentDay;
    const start = startMonth * 100 + startDay;
    const end = endMonth * 100 + endDay;

    if (start <= end) {
      return current >= start && current <= end;
    } else {
      return current >= start || current <= end;
    }
  }

  ngAfterViewInit(): void {
    this.motion = window.matchMedia('(prefers-reduced-motion: reduce)');
    this.motion.addEventListener('change', this.refresh);
    document.addEventListener('visibilitychange', this.refresh);
    this.refresh();
  }

  ngOnDestroy(): void {
    this.motion?.removeEventListener('change', this.refresh);
    document.removeEventListener('visibilitychange', this.refresh);
    this.stopSnow();
  }

  private stopSnow(): void {
    if (this.intervalId !== undefined) clearInterval(this.intervalId);
    this.intervalId = undefined;
    this.cleanup.forEach(id => clearTimeout(id));
    this.cleanup.clear();
    this.containerEl?.remove();
    this.containerEl = undefined;
  }

  private startSnow(): void {
    const el = this.containerRef.nativeElement;
    const containerEl = document.createElement('div');
    containerEl.classList.add('snowflake-container');
    el.appendChild(containerEl);
    this.containerEl = containerEl;

    this.intervalId = window.setInterval(() => {
      if (!this.isDateInRange(11, 24, 11, 26)) { this.stopSnow(); return; }
      const snowflake = document.createElement('div');
      snowflake.classList.add('snowflake');

      // Random properties
      const left = Math.random() * 100 + 'vw';
      const animationDuration = Math.random() * 3 + 3 + 's'; // 3-6s
      const opacity = Math.random() * 0.5 + 0.3; // 0.3 - 0.8
      const size = Math.random() * 5 + 3 + 'px'; // 3-8px

      snowflake.style.left = left;
      snowflake.style.animationDuration = animationDuration;
      snowflake.style.opacity = opacity.toString();
      snowflake.style.width = size;
      snowflake.style.height = size;

      containerEl.appendChild(snowflake);

      // Remove after animation
      const timer = window.setTimeout(() => {
        this.cleanup.delete(timer);
        if (snowflake.parentNode) {
          snowflake.parentNode.removeChild(snowflake);
        }
      }, parseFloat(animationDuration) * 1000);
      this.cleanup.add(timer);
    }, 200);
  }
}
